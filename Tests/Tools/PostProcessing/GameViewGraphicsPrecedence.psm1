<#
Independent installed C#/Game View precedence campaign. Invoke through
TestInstalledGraphicsSettings.ps1 -GameViewGraphicsPrecedence. The ordinary
matrix and archived temporal observer protocols are deliberately untouched.
Each command requires an actual protected native CTA/read-model observation;
collection or a managed receipt alone cannot certify UI precedence.
Rejected controls additionally require actual Before/After Composited readbacks.
The image-only pre-request command is not a new precedence case; each pair
pins camera/view/pose/settings/fence ownership and compares exact RGBA8 bytes.
Underlying-only output is labelled separately from proven editor sampling.
#>
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$script:Shared=Import-Module (Join-Path $PSScriptRoot 'GameViewGraphicsMatrix.psm1') -Force -PassThru
function P-Require([bool]$ok,[string]$why){if(!$ok){throw $why}}
function P-Read([string]$path){& $script:Shared {param($p) Matrix-Read $p} $path}
function P-Write([string]$path,$value){& $script:Shared {param($p,$v) Matrix-WriteJson $p $v} $path $value}
function P-Start($exe,$arguments,$root,$environment){& $script:Shared {param($e,$a,$r,$v) Matrix-Start $e $a $r $v} $exe $arguments $root $environment}
function P-Stop($owner){& $script:Shared {param($o) Matrix-Stop $o} $owner}
function P-Tool($port,$name,$arguments=@{}){& $script:Shared {param($p,$n,$a) Matrix-Tool $p $n $a} $port $name $arguments}
function P-Value($snapshot,[int]$id){if($snapshot.ContainsKey('aaMode') -and $id -eq 64){return $snapshot.aaMode};$rows=@($snapshot.values|Where-Object {[int]$_.id -eq $id});P-Require ($rows.Count -eq 1) "Snapshot lacks unique setting $id.";return $rows[0].value}
function P-Override($preview,[int]$id){$rows=@($preview.overrides|Where-Object {[int]$_.id -eq $id});P-Require ($rows.Count -le 1) 'Duplicate preview override.';if($rows.Count){return $rows[0]};return $null}
function P-Source($preview,[int]$id){$rows=@($preview.sources|Where-Object {[int]$_.id -eq $id});P-Require ($rows.Count -eq 1) "Missing source $id.";return $rows[0]}
function P-GameSource($preview,[int]$id){$s=P-Source $preview $id;P-Require ($s.source -in @('Game','ManagedGameplay')) "Setting $id was not Game-owned."}
function P-Same($a,$b){return (($a|ConvertTo-Json -Depth 40 -Compress) -ceq ($b|ConvertTo-Json -Depth 40 -Compress))}
function Test-GameViewGraphicsRejectedImagePair {
	param([string]$LaneRoot,[string]$RunNonce,[string]$BootId,[string]$HostType,[string]$CaseId,[string]$BeforeCommand,[string]$AfterCommand)
	P-Require ([ulong]$BeforeCommand -gt 0 -and [ulong]$AfterCommand -gt [ulong]$BeforeCommand) 'Rejected-image commands are absent or out of order.'
	$images=@();$hashes=@()
	foreach($pair in @(@{id=$BeforeCommand;role='Before'},@{id=$AfterCommand;role='After'})){
		$name='precedence-image-'+$pair.id+'.json';$path=Join-Path $LaneRoot $name;P-Require (Test-Path -LiteralPath $path) 'Completed rejected-request image acknowledgement is absent.'
		$n=P-Read $path
		P-Require ($n.schemaVersion -eq 1 -and $n.fixtureId -ceq 'game-view-graphics-rejected-image-v1' -and $n.runNonce -ceq $RunNonce -and $n.bootId -ceq $BootId -and $n.hostType -ceq $HostType -and $n.caseId -ceq $CaseId -and [string]$n.commandId -ceq $pair.id -and [string]$n.beforeCommandId -ceq $BeforeCommand -and $n.role -ceq $pair.role) 'Rejected-image lane/boot/command/phase differs.'
		P-Require ($n.status -ceq 'Observed' -and $n.normalOutput -and $n.imageStage -ceq 'Composited' -and $n.scope -cin @('UnderlyingComposited','DisplayedComposited')) 'Rejected-image output was not a real normal composited readback.'
		P-Require (@($n.extent).Count -eq 2 -and $n.extent[0] -gt 0 -and $n.extent[1] -gt 0 -and ([ulong]$n.extent[0]*[ulong]$n.extent[1]) -le 16777216 -and [ulong]$n.byteCount -eq ([ulong]$n.extent[0]*[ulong]$n.extent[1]*4)) 'Rejected-image byte extent is invalid.'
		$imagePath=[IO.Path]::GetFullPath((Join-Path $LaneRoot $n.imagePath));P-Require ([IO.Path]::GetDirectoryName($imagePath) -ieq [IO.Path]::GetFullPath($LaneRoot) -and [IO.Path]::GetFileName($imagePath) -ceq ('precedence-image-'+$pair.id+'.rgba8')) 'Rejected-image artifact escaped its owned lane.'
		P-Require ((Get-Item -LiteralPath $imagePath).Length -eq [ulong]$n.byteCount -and (Get-FileHash -LiteralPath $imagePath -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $n.imageSha256) 'Rejected-image artifact size/hash differs.'
		$o=$n.owner;P-Require ([ulong]$o.frameId -gt 0 -and [ulong]$o.settingsRevision -gt 0 -and [ulong]$o.targetGeneration -gt 0 -and [ulong]$o.viewLifetime -gt 0 -and [ulong]$o.commandSerial -gt 0 -and [ulong]$o.submissionSerial -gt 0 -and [ulong]$o.completionSerial -ge [ulong]$o.submissionSerial -and $o.cameraId) 'Rejected-image native frame/fence/view owner is absent.'
		$kind=if($HostType -ceq 'EditorGameView'){0}else{2};P-Require ($o.outputKind -eq $kind -and $o.viewType -eq 0) 'Rejected image came from another output route.'
		if($n.scope -ceq 'DisplayedComposited'){$d=$n.display;P-Require ($HostType -ceq 'EditorGameView' -and $null -ne $d -and [ulong]$d.sampledGeneration -eq [ulong]$o.targetGeneration -and [ulong]$d.contentSerial -gt 0 -and [ulong]$d.submitSerial -gt 0 -and [ulong]$d.completionSerial -ge [ulong]$d.submitSerial) 'Rejected-image display sampling is unqualified.'}
		else{P-Require ($null -eq $n.display) 'Underlying-only image falsely carries display proof.'}
		P-Require (@($n.pose.draws).Count -gt 0 -and @($n.pose.draws).Count -le 128) 'Rejected-request image has no bounded frozen visible geometry owner.'
		foreach($key in @('view','projection')){P-Require (@($n.pose[$key]).Count -eq 16 -and @($n.pose[$key]|Where-Object {![double]::IsFinite([double]$_)}).Count -eq 0) 'Rejected-image camera matrix is incomplete/nonfinite.'}
		foreach($key in @('cameraLocal','originOffset')){P-Require (@($n.pose[$key]).Count -eq 3 -and @($n.pose[$key]|Where-Object {![double]::IsFinite([double]$_)}).Count -eq 0) 'Rejected-image canonical pose is incomplete/nonfinite.'}
		P-Require (@($n.pose.originCell).Count -eq 3 -and @($n.pose.originCell|Where-Object {[string]$_ -notmatch '^-?[0-9]+$'}).Count -eq 0) 'Rejected-image exact origin is absent.'
		foreach($draw in $n.pose.draws){P-Require ($draw.objectId -and $draw.meshId -and $draw.materialId -and @($draw.model).Count -eq 16 -and @($draw.model|Where-Object {![double]::IsFinite([double]$_)}).Count -eq 0) 'Rejected-image retained geometry pose is incomplete.'}
		$images+=@{metadata=$n;bytes=[IO.File]::ReadAllBytes($imagePath)};$hashes+=@{metadata=$name;metadataSha256=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant();image=$n.imagePath;imageSha256=$n.imageSha256;scope=$n.scope}
	}
	$b=$images[0].metadata;$a=$images[1].metadata
	P-Require ([ulong]$a.owner.frameId -gt [ulong]$b.owner.frameId -and [ulong]$a.owner.commandSerial -ne [ulong]$b.owner.commandSerial) 'Rejected-request image reused its before frame/command.'
	foreach($key in @('targetGeneration','viewLifetime','outputId','outputKind','viewType','cameraId')){P-Require ([string]$b.owner[$key] -ceq [string]$a.owner[$key]) 'Rejected-request images do not share one exact camera/view/target.'}
	foreach($key in @('extent','nativeFormat','sourceEncoding','deliveredEncoding','pose')){P-Require (P-Same $b[$key] $a[$key]) 'Rejected-request images differ in fixed pose, geometry, extent or transfer.'}
	foreach($key in @('revision','project','play','renderer','backend')){P-Require ([string]$b.canonicalGame[$key] -ceq [string]$a.canonicalGame[$key]) 'Rejected-request image changed canonical owner.'}
	P-Require ((P-Same $b.canonicalGame.values $a.canonicalGame.values) -and (P-Same $b.viewSettings.values $a.viewSettings.values)) 'Rejected-request image changed effective settings.'
	$before=$images[0].bytes;$after=$images[1].bytes
	# Run the complete comparison in the framework; PowerShell only searches
	# for one actual spatial RGB variation to reject blank/constant controls.
	P-Require ([System.Linq.Enumerable]::SequenceEqual[byte]($before,$after)) 'Rejected C# request changed pixels at the fixed pose.'
	$signal=0
	for($i=4;$i -lt $before.Length -and $signal -eq 0;$i+=4){for($channel=0;$channel -lt 3;$channel++){$signal=[Math]::Max($signal,[Math]::Abs([int]$before[$i+$channel]-[int]$before[$channel]))}}
	P-Require ($signal -gt 0) 'Rejected-request image has no visible nonconstant signal.'

	return @{status='Passed';imageStage='Composited';changedByteCount=0;exactByteEquality=$true;visibleSignalRange=$signal;captures=$hashes;displayedBoth=($b.scope -ceq 'DisplayedComposited' -and $a.scope -ceq 'DisplayedComposited')}
}

# A frozen emissive triangle gives the rejection pair a nonconstant visible
# signal. It uses the ordinary OBJ/material importer and authored scene path.
function P-AddRejectedImageGeometry([string]$Project,$Scene){
	$assets=Join-Path $Project 'Assets';$meshId='78000000000000000000000000000001';$materialId='78000000000000000000000000000002'
	$obj=Join-Path $assets 'PrecedenceTriangle.obj'
	[IO.File]::WriteAllText($obj,"v -1.2 -0.8 0`nv 1.1 -0.6 0`nv 0.2 1.0 0`nvt 0 0`nvt 1 0`nvt 0.5 1`nvn 0 0 1`nf 1/1/1 2/2/1 3/3/1`n")
	P-Write ($obj+'.meta') @{guid=$meshId;importerName='MeshImporter';lastModified=0;sourcePath='PrecedenceTriangle.obj';compiledPath='PrecedenceTriangle.temf';settings=@{}}
	$material=Join-Path $assets 'PrecedenceSignal.tmat';$writer=[IO.BinaryWriter]::new([IO.File]::Create($material))
	try{$writer.Write([uint32]0x54414d54);$writer.Write([uint16]1);$writer.Write([uint16]100);foreach($v in @(1,0,0)){$writer.Write([uint32]$v)};$writer.Write([byte[]]::new(16));foreach($v in @(0,0,0,1, .15,.45,.8, 0,1,1,1,.5)){$writer.Write([single]$v)};foreach($v in @(0,0,100,100)){$writer.Write([uint32]$v)}}finally{$writer.Dispose()}
	P-Write ($material+'.meta') @{guid=$materialId;importerName='MaterialImporter';lastModified=0;sourcePath='PrecedenceSignal.tmat';compiledPath='PrecedenceSignal.tmat';settings=@{}}
	$transform=$Scene.objects[0].components.Transform|ConvertTo-Json -Depth 30|ConvertFrom-Json -AsHashtable
	$transform.WorldPose.position.offsetMetres=@(0,1,0);$transform.ParentRelativePose.translationMetres=@(0,1,0)
	$Scene.objects+=@(@{uuid='78000000000000000000000000000003';name='FrozenRejectedImageSignal';components=@{Transform=$transform;MeshRenderComponent=@{meshId=$meshId;materialId=$materialId}}})
	# Importers legitimately refresh sidecars; source geometry/material bytes are immutable.
	return @($obj,$material)
}

# Export validation intentionally refuses uncooked authored assets. Materialize
# the disposable project's geometry through the same installed editor importer
# used by normal projects, before the headless packager reads its dependency set.
function P-MaterializeRejectedImageGeometry([string]$Install,[string]$Project,[string]$Root,[int]$Port,[hashtable]$Authored){
	$work=Join-Path $Root 'asset-materialization';$null=[IO.Directory]::CreateDirectory($work)
	$prefs=Join-Path $work 'preferences.json';P-Write $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true}
	P-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Precedence materializer port already has an owner.'
	$proof=@{schemaVersion=1;status='Pending';project=$Project;port=$Port;imports=@();failure=''}
	$owner=P-Start (Join-Path $Install 'Editor/TerraEngine-Editor.exe') @('--project',$Project) $work @{TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1';TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT='';TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT=''}
	try{
		$clock=[Diagnostics.Stopwatch]::StartNew();$ready=$false
		while($clock.Elapsed.TotalSeconds -lt 120){
			try{$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
				if($listeners.Count -eq 1 -and $listeners[0].OwningProcess -eq $owner.process.Id){$state=P-Tool $Port 'project.state';if($state.hasProject -and [IO.Path]::GetFullPath($state.projectRoot) -ieq [IO.Path]::GetFullPath($Project) -and !$state.assetImportsActive){$ready=$true;break}}}catch{}
			P-Require (!$owner.process.HasExited) 'Precedence materializer exited before readiness.';Start-Sleep -Milliseconds 200
		};P-Require $ready 'Precedence materializer never became ready.'
		$build=[IO.Path]::GetFullPath((Join-Path $Project 'Build/Assets'));$prefix=$build.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar
		foreach($asset in @(@{path='PrecedenceSignal.tmat';guid='78000000000000000000000000000002'},@{path='PrecedenceTriangle.obj';guid='78000000000000000000000000000001'})){
			$queued=P-Tool $Port 'asset.import' @{path=$asset.path;force=$true};$clock.Restart();$settled=0;$accepted=$null
			while($clock.Elapsed.TotalSeconds -lt 180){
				P-Require (!$owner.process.HasExited) 'Precedence materializer exited during asset import.'
				$state=P-Tool $Port 'project.state';$listed=P-Tool $Port 'asset.list' @{search=$asset.path};$rows=@($listed.assets|Where-Object {$_.path -ceq $asset.path})
				if($rows.Count -eq 1){
					$row=$rows[0];P-Require ($row.guid -ieq $asset.guid) 'The ordinary importer replaced a pinned fixture asset UUID.'
					if($row.compiledPath){
						P-Require (![IO.Path]::IsPathRooted($row.compiledPath)) 'Cooked fixture path must remain relative to Build/Assets.'
						$cooked=[IO.Path]::GetFullPath((Join-Path $build $row.compiledPath));P-Require ($cooked.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) 'Cooked fixture asset escaped its disposable build root.'
						if(!$state.assetImportsActive -and $row.status -ceq 'known' -and (Test-Path -LiteralPath $cooked -PathType Leaf) -and (Get-Item -LiteralPath $cooked).Length -gt 0){$settled++;if($settled -ge 3 -and $clock.Elapsed.TotalMilliseconds -ge 300){$accepted=@{path=$row.path;guid=$row.guid;compiledPath=$row.compiledPath;cookedSha256=(Get-FileHash -LiteralPath $cooked -Algorithm SHA256).Hash.ToLowerInvariant();cookedBytes=(Get-Item -LiteralPath $cooked).Length;queued=$queued};break}}else{$settled=0}
					}
				};Start-Sleep -Milliseconds 150
			}
			P-Require ($null -ne $accepted) "Ordinary import did not publish a cooked fixture asset: $($asset.path). See asset-materialization/stdout.log."
			$proof.imports+=@($accepted)
		}
		foreach($file in $Authored.Keys){P-Require ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ceq $Authored[$file]) 'Ordinary fixture cook changed pinned authored source bytes.'}
		$proof.status='Imported'
	}catch{$proof.status='Failed';$proof.failure=$_.Exception.Message;throw}finally{$proof.lifecycle=P-Stop $owner;P-Write (Join-Path $work 'materialization.json') $proof}
	P-Require (!$proof.lifecycle.forcedTermination -and $proof.lifecycle.exitCode -eq 0) 'Precedence materializer did not exit cleanly.'
	P-Require (!(Select-String -LiteralPath (Join-Path $work 'stdout.log'),(Join-Path $work 'stderr.log') -Pattern 'Validation Error|VUID-' -Quiet)) 'Vulkan validation error in the owned materializer.'
	return $proof
}

function Get-GameViewGraphicsPrecedenceCases([string]$HostType){
	if($HostType -ceq 'ExportedRuntime'){return @('export-authored-isolation','export-managed-accepted','export-managed-same-value','export-managed-invalid')}
	return @('authored-startup','preview-explicit-off','managed-accepted-aa','preview-before-same-value','managed-same-value','preview-before-rejection','managed-invalid-rejected','managed-unrelated-camera','compatible-preview','managed-compatible-survivor','coupled-preview','managed-coupled-clear','editor-reclaim','panel-close','managed-while-closed','panel-reopen','camera-suspend','managed-without-preview-camera','camera-restore')
}
function Test-GameViewGraphicsPrecedenceEvidence {
	param([hashtable]$Observation,[string]$LaneRoot,[string]$RunNonce,[string]$HostType)
	$result=@{hostType=$HostType;status='Unverified';cases=@();failure=''}
	try{
		P-Require ($Observation.schemaVersion -eq 1 -and $Observation.fixtureId -ceq 'game-view-graphics-precedence-v1' -and $Observation.runNonce -ceq $RunNonce -and $Observation.hostType -ceq $HostType -and $Observation.bootId) 'Managed precedence identity differs.'
		P-Require ($Observation.status -cne 'Failed') "Managed failure: $($Observation.failure)"
		$required=@(Get-GameViewGraphicsPrecedenceCases $HostType)
		P-Require (P-Same @($Observation.requiredCases) $required) 'Required precedence cases changed.'
		$seen=@{};$lastNative=$null
		foreach($attempt in $Observation.attempts){
			P-Require ($attempt.caseId -cin $required -and !$seen.ContainsKey($attempt.caseId)) 'Unknown or duplicate precedence case.';$seen[$attempt.caseId]=$true
			$row=@{caseId=$attempt.caseId;status='Unverified';reason=$attempt.reason};$result.cases+=@($row)
			if(!$attempt.nativeObserved){continue}
			$path=[IO.Path]::GetFullPath((Join-Path $LaneRoot $attempt.nativeEvidenceFile))
			P-Require ([IO.Path]::GetDirectoryName($path) -ieq [IO.Path]::GetFullPath($LaneRoot)) 'Native evidence escaped its owned lane.'
			P-Require ([IO.Path]::GetFileName($path) -ceq ('precedence-evidence-'+$attempt.commandId+'.json')) 'Native evidence path/command differs.'
			if(!(Test-Path -LiteralPath $path)){continue};$n=P-Read $path
			P-Require ($n.schemaVersion -eq 1 -and $n.fixtureId -ceq 'game-view-graphics-precedence-evidence-v1' -and $n.runNonce -ceq $RunNonce -and $n.bootId -ceq $Observation.bootId -and $n.hostType -ceq $HostType -and $n.caseId -ceq $attempt.caseId -and [string]$n.commandId -ceq [string]$attempt.commandId) 'Native precedence identity differs.'
			$row.nativeEvidenceFile=$attempt.nativeEvidenceFile;$row.nativeSha256=(Get-FileHash $path -Algorithm SHA256).Hash.ToLowerInvariant()
			$waitingCase=$attempt.caseId -in @('camera-suspend','managed-without-preview-camera')
			$waitingRead=$waitingCase -and $n.ContainsKey('after') -and $n.after.ContainsKey('preview') -and $n.after.preview.ContainsKey('status') -and ([string]$n.after.preview.status -in @('WaitingForCamera','0'))
			if($n.status -cne 'Observed' -or (!$n.backendAvailable -and !($waitingCase -and $waitingRead))){continue}
			if(!$n.ContainsKey('before') -or !$n.ContainsKey('after')){continue};$b=if($null -ne $lastNative){$lastNative.after}else{$n.before};$a=$n.after
			if(!$a.ContainsKey('preview') -or !$a.ContainsKey('game') -or !$a.ContainsKey('panel')){continue}
			$receipt=$attempt.managedRequest
			if($attempt.actor -ceq 'managed'){
				P-Require ($null -ne $receipt -and [ulong]$receipt.requestId -gt 0 -and [ulong]$receipt.sequence -gt 0) 'Missing actual managed receipt.'
				if(!$n.ContainsKey('managedReceipt')){continue}
				$nativeReceipt=$n.managedReceipt
				P-Require ([string]$nativeReceipt.requestId -ceq [string]$receipt.requestId -and [ulong]$nativeReceipt.effectiveRevision -eq [ulong]$receipt.effectiveRevision -and [ulong]$nativeReceipt.appliedFrameId -eq [ulong]$receipt.appliedFrameId) 'Independent native/managed receipts differ.'
				$nativeState=[string]$nativeReceipt.state
				P-Require ($nativeState -ceq $receipt.state -or ($nativeState -ceq '5' -and $receipt.state -ceq 'Applied') -or ($nativeState -ceq '6' -and $receipt.state -ceq 'Rejected')) 'Native managed receipt state differs.'
				if($nativeReceipt.ContainsKey('reason') -and $nativeState -ceq $receipt.state){P-Require ($nativeReceipt.reason -ceq $receipt.reason) 'Native managed receipt reason differs.'}
				$invalid=$attempt.caseId -in @('managed-invalid-rejected','export-managed-invalid')
				if($invalid){P-Require ($receipt.state -ceq 'Rejected' -and $receipt.reason -ceq 'InvalidValue' -and ([ulong]$attempt.beforeGame.revision -eq [ulong]$attempt.afterGame.revision -and (P-Same $attempt.beforeGame.values $attempt.afterGame.values))) 'Invalid request did not reject atomically.'; $row.rejectedImage=Test-GameViewGraphicsRejectedImagePair $LaneRoot $RunNonce $Observation.bootId $HostType $attempt.caseId ([string]$attempt.rejectedImageBeforeCommandId) ([string]$attempt.rejectedImageAfterCommandId)}
				else{P-Require ($receipt.state -ceq 'Applied' -and [ulong]$receipt.effectiveRevision -gt 0 -and [ulong]$receipt.appliedFrameId -gt 0) 'Managed receipt is not an actual applied publication.'
					$affected=if($attempt.caseId -ceq 'managed-coupled-clear'){66}else{64};P-Require ($affected -in $receipt.affectedSettings) 'Same-value/accepted receipt lacks affected setting.'
					if($attempt.caseId -cne 'managed-unrelated-camera'){P-Require ([ulong]$a.game.revision -eq [ulong]$receipt.effectiveRevision -and [ulong]$a.game.frameId -ge [ulong]$receipt.appliedFrameId) 'Read model did not observe managed publication.'}}
			}
			if($HostType -ceq 'ExportedRuntime'){
				if(!$n.ContainsKey('hostProof')){continue};$h=$n.hostProof
				P-Require (!$a.preview.exists -and !$a.panel.exists -and !$h.editorMode -and $h.normalOutput -and [ulong]$h.frameId -gt 0 -and [ulong]$h.submissionSerial -gt 0 -and [ulong]$h.completionSerial -ge [ulong]$h.submissionSerial -and [ulong]$h.settingsRevision -eq [ulong]$a.game.revision) 'Export evidence is not isolated normal runtime output.'
				$expected=if($attempt.caseId -ceq 'export-authored-isolation'){0}else{1};P-Require ((P-Value $a.game 64) -eq $expected) 'Export canonical AA differs.'
			}else{
				if(!$a.preview.exists){continue}
				if($attempt.actor -ceq 'previewPatch'){
					if(!$n.ContainsKey('previewReceipt')){continue}
					P-Require (([string]$n.previewReceipt.state -in @('Applied','5')) -and [ulong]$n.previewReceipt.requestId -gt 0 -and [ulong]$n.previewReceipt.effectiveRevision -eq [ulong]$a.preview.revision -and [ulong]$n.previewReceipt.appliedFrameId -gt 0 -and [ulong]$a.preview.effective.frameId -ge [ulong]$n.previewReceipt.appliedFrameId) "Preview action $($attempt.caseId) did not publish. Receipt $($n.previewReceipt.state)/$($n.previewReceipt.reason)."
				}
				$aa=P-Override $a.preview 64
				switch($attempt.caseId){
					'authored-startup' {P-Require ((P-Value $a.game 64) -eq 0) 'Authored baseline is not AA Off.'}
					{$_ -in @('preview-explicit-off','preview-before-same-value','preview-before-rejection','editor-reclaim')} {P-Require ($null -ne $aa -and $aa.value -eq 0 -and (P-Source $a.preview 64).source -ceq 'EditorPreview') 'Explicit Off/reclaim was not an accepted preview override.'}
					{$_ -in @('managed-accepted-aa','managed-same-value')} {
						P-Require ($null -eq $aa) 'Affected AA override survived.'
						P-GameSource $a.preview 64
						P-Require ($a.preview.effective -and (P-Value $a.preview.effective 64) -eq (P-Value $a.game 64)) 'Preview kept stale AA after the accepted Game write.'
					}
					'managed-invalid-rejected' {P-Require ((P-Same $b.preview.overrides $a.preview.overrides) -and (P-Same $b.preview.sources $a.preview.sources)) 'Rejected managed request changed preview intent.'}
					'managed-unrelated-camera' {P-Require ($receipt.target.camera.cameraId -cne $a.preview.target.camera.cameraId -and (P-Same $b.preview.overrides $a.preview.overrides) -and (P-Same $b.preview.sources $a.preview.sources)) 'Unrelated camera edited displayed preview.'}
					'compatible-preview' {P-Require ($null -ne $aa -and (P-Override $a.preview 65).value -eq .25) 'Compatible preview values missing.'}
					'managed-compatible-survivor' {
						P-Require ($null -eq $aa -and (P-Override $a.preview 65).value -eq .25) 'Compatible exposure override was cleared.'
						P-GameSource $a.preview 64
						P-Require ($a.preview.effective -and (P-Value $a.preview.effective 64) -eq (P-Value $a.game 64)) 'Preview kept stale AA while retaining the compatible exposure override.'
					}
					'coupled-preview' {
						$mode=P-Override $a.preview 89; $scale=P-Override $a.preview 66; $sharp=P-Override $a.preview 90
						P-Require ($null -ne $mode -and $null -ne $scale -and $null -ne $sharp -and $mode.value -eq 1 -and $scale.value -eq .5 -and $sharp.value -gt 0) 'Coupled preview was not accepted.'
					}
					'managed-coupled-clear' {foreach($id in @(66,89,90)){P-Require ($null -eq (P-Override $a.preview $id)) 'Affected/conflicting companion survived.';$source=P-Source $a.preview $id;$reason=if($source.ContainsKey('clearReason')){$source.clearReason}else{$source.reason};P-Require ($null -ne $reason -and [string]$reason -notin @('None','0')) 'Companion clear has no reason.'};P-Require ($null -ne $aa -and (P-Override $a.preview 65).value -eq .25) 'Unrelated preview intent did not survive.'}
					'panel-close' {P-Require (!$a.panel.open) 'Actual popup did not close.'}
					'managed-while-closed' {P-Require (!$a.panel.open -and [ulong]$a.panel.updateSerial -eq [ulong]$b.panel.updateSerial -and $null -eq $aa) 'Closed panel updated or managed precedence failed.'}
					'panel-reopen' {P-Require ($a.panel.open -and $a.panel.ContainsKey('firstPublicationUpdate') -and $a.panel.firstPublicationUpdate.firstAfterPublication -and [ulong]$a.panel.firstPublicationUpdate.gameRevision -eq [ulong]$a.game.revision -and [ulong]$a.panel.gameRevision -eq [ulong]$a.game.revision -and [ulong]$a.panel.previewRevision -eq [ulong]$a.preview.revision -and (P-Value $a.game 64) -eq 0) 'Reopened popup did not show first coherent publication.'}
					'camera-suspend' {P-Require ($attempt.cameraActivity.mutationObserved -and !$attempt.cameraActivity.requestedActive -and @($attempt.cameraActivity.objects).Count -eq 2 -and @($attempt.cameraActivity.objects|Where-Object {$_.active -or $_.activeInHierarchy}).Count -eq 0) 'Real deferred camera disable was not observed.';P-Require (([string]$a.preview.status -in @('WaitingForCamera','0'))) 'Displayed camera remained active.'}
					'managed-without-preview-camera' {P-Require (([string]$a.preview.status -in @('WaitingForCamera','0')) -and (P-Value $a.game 64) -eq 1) 'Game write did not remain usable without preview camera.'}
					'camera-restore' {P-Require ($attempt.cameraActivity.mutationObserved -and $attempt.cameraActivity.requestedActive -and @($attempt.cameraActivity.objects).Count -eq 2 -and @($attempt.cameraActivity.objects|Where-Object {!$_.active -or !$_.activeInHierarchy}).Count -eq 0) 'Real deferred camera restore was not observed.';P-Require (([string]$a.preview.status -in @('Ready','1')) -and $null -ne $a.preview.target) 'Actual camera was not restored.'}
				}
			}
			$row.status='Passed';$row.reason='Independent receipt/read-model assertions passed.';$lastNative=$n
		}
		if($Observation.status -ceq 'Collected' -and $seen.Count -eq $required.Count -and @($result.cases|Where-Object status -cne 'Passed').Count -eq 0){$result.status='Passed'}
	}catch{$result.status=if($_.Exception.Message -match 'property .* cannot be found|Cannot index into a null|method on a null'){'Unverified'}else{'Failed'};$result.failure=$_.Exception.Message}
	return $result
}
function Invoke-GameViewGraphicsPrecedence {
	param([string]$InstallRoot,[string]$OutputDirectory,[int]$McpPort=43207,[int]$TimeoutSeconds=900)
	$install=[IO.Path]::GetFullPath($InstallRoot);$root=[IO.Path]::GetFullPath($OutputDirectory)
	P-Require (!(Test-Path -LiteralPath $root)) 'Evidence root must be fresh.'
	P-Require (!$root.StartsWith($install.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase) -and !$install.StartsWith($root.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase) -and $root -ine $install) 'Evidence/install trees must be disjoint.'
	$null=[IO.Directory]::CreateDirectory($root);$nonce=[guid]::NewGuid().ToString('N')
	$report=@{schemaVersion=1;fixtureId='game-view-graphics-precedence-v1';runNonce=$nonce;status='Unverified';installIdentities=@{};lanes=@();failure=''}
	try{
		$template=Join-Path $install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject';$fixture=Join-Path $install 'Tests/Fixtures/PostProcessing'
		foreach($relative in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine-Export.exe','Editor/TerraEngine.dll','Editor/Managed/TerraEngine.CSharp.dll','Tests/Fixtures/PostProcessing/Scripts/GameViewGraphicsPrecedenceFixture.cs')){
			$file=Join-Path $install $relative;P-Require (Test-Path -LiteralPath $file) "Missing installed prerequisite $relative";$report.installIdentities[$relative]=(Get-FileHash $file -Algorithm SHA256).Hash.ToLowerInvariant()
		}
		$project=Join-Path $root 'Project';foreach($dir in @('Assets/Scenes','Assets/Scripts','ProjectSettings','BuildProfiles','Build/Assembly-CSharp/References')){$null=[IO.Directory]::CreateDirectory((Join-Path $project $dir))}
		$scene=P-Read (Join-Path $template 'Assets/Scenes/Startup.tescene');$a=$scene.objects[0];$a.name='CameraA'
		$b=$a|ConvertTo-Json -Depth 60|ConvertFrom-Json -AsHashtable;$b.name='CameraB';$b.uuid='76000000000000000000000000000002'
		$c=$scene.objects[1];$c.name='GameViewGraphicsPrecedenceFixture';$c.uuid='76000000000000000000000000000003'
		$bindings=@($c.components.Script.BindingsJson|ConvertFrom-Json -AsHashtable);P-Require ($bindings.Count -eq 1) 'Canonical binding is ambiguous.'
		$bindings[0].className=$c.name;$bindings[0].bindingId='77000000000000000000000000000001';$c.components.Script.BindingsJson=ConvertTo-Json -InputObject $bindings -Compress -Depth 30
		$scene.objects=@($a,$b,$c);$imageGeometry=@(P-AddRejectedImageGeometry $project $scene);$scenePath=Join-Path $project 'Assets/Scenes/Startup.tescene';P-Write $scenePath $scene
		P-Write (Join-Path $project 'game.json') @{name='GameViewGraphicsPrecedence';gameId=$nonce;version='1.0.0';startupScene='Scenes/Startup.tescene'}
		P-Write (Join-Path $project 'ProjectSettings/ProjectSettings.terra') @{projectDisplayName='GameViewGraphicsPrecedence'}
		$render=Join-Path $project 'ProjectSettings/RenderSettings.json';Copy-Item (Join-Path $template 'ProjectSettings/RenderSettings.json') $render
		$settings=P-Read $render;$settings.settings.variableRateShading=$false;P-Write $render $settings
		$profile=Join-Path $project 'BuildProfiles/precedence.json'
		# Validation is opt-in on this owned test export profile only.
		$exportProfile=P-Read (Join-Path $template 'BuildProfiles/correctness.json')
		$exportProfile.enableVulkanValidationLayers=$true;P-Write $profile $exportProfile
		Copy-Item (Join-Path $fixture 'Assembly-CSharp.csproj') $project;Copy-Item (Join-Path $fixture 'Scripts/GameViewGraphicsPrecedenceFixture.cs') (Join-Path $project 'Assets/Scripts')
		Copy-Item (Join-Path $install 'Editor/Managed/TerraEngine.CSharp.dll') (Join-Path $project 'Build/Assembly-CSharp/References');Copy-Item (Join-Path $install 'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll') (Join-Path $project 'Build/Assembly-CSharp/References')
		$authored=@{};foreach($file in (@($scenePath,$render)+$imageGeometry)){$authored[$file]=(Get-FileHash $file -Algorithm SHA256).Hash};$report.authored=$authored
		$report.materialization=P-MaterializeRejectedImageGeometry $install $project $root $McpPort $authored
		# Export before any editor override: the package's authored baseline is an
		# independent normal runtime, never a copied editor-preview publication.
		$exportRoot=Join-Path $root 'export';$null=[IO.Directory]::CreateDirectory($exportRoot);$package=Join-Path $root 'Package'
		$export=P-Start (Join-Path $install 'Editor/TerraEngine-Export.exe') @('--project',$project,'--profile',$profile,'--output',$package,'--evidence',$exportRoot,'--run-id',$nonce) $exportRoot @{}
		try{P-Require ($export.process.WaitForExit(900000)) 'Precedence export timed out.';P-Require ($export.process.ExitCode -eq 0) 'Precedence export failed.'}finally{$report.exportLifecycle=P-Stop $export}
		$launcher=& $script:Shared {param($output,$bundle) Matrix-ExportedLauncher $output $bundle} $exportRoot $package
		$report.exportIdentities=@{};foreach($file in @($launcher,[IO.Path]::ChangeExtension($launcher,'.tepak'))){P-Require (Test-Path $file) 'Export archive absent.';$report.exportIdentities[[IO.Path]::GetFileName($file)]=(Get-FileHash $file -Algorithm SHA256).Hash}
		foreach($hostType in @('EditorGameView','ExportedRuntime')){
			$lane=Join-Path $root $hostType;$null=[IO.Directory]::CreateDirectory($lane)
			$envs=@{TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_ROOT=$lane;TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_RUN_NONCE=$nonce;TERRAENGINE_GAME_VIEW_GRAPHICS_PRECEDENCE_HOST_TYPE=$hostType;TERRAENGINE_GRAPHICS_FIXTURE_DATA_ROOT=(Join-Path $lane 'SaveData');TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'}
			$exe=$launcher;$arguments=@()
			if($hostType -ceq 'EditorGameView'){
				P-Require (@(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Editor port already has an owner.'
				$prefs=Join-Path $lane 'preferences.json';P-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$McpPort;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true}
				$envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;$exe=Join-Path $install 'Editor/TerraEngine-Editor.exe';$arguments=@('--project',$project)
			}
			$owner=P-Start $exe $arguments $lane $envs;$entry=@{hostType=$hostType;status='Unverified';pid=$owner.process.Id;failure=''};$report.lanes+=@($entry)
			try{
				$clock=[Diagnostics.Stopwatch]::StartNew()
				if($hostType -ceq 'EditorGameView'){
					$ready=$false
					while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds){
						try{$listeners=@(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue);P-Require ($listeners.Count -eq 1 -and $listeners[0].OwningProcess -eq $owner.process.Id) 'Editor listener is not owned.';$s=P-Tool $McpPort 'project.state';if($s.hasProject -and [IO.Path]::GetFullPath($s.projectRoot) -ieq $project -and !$s.assetImportsActive){$ready=$true;break}}catch{}
						P-Require (!$owner.process.HasExited) 'Editor exited before readiness.';Start-Sleep -Milliseconds 200
					};P-Require $ready 'Editor did not become ready.';$null=P-Tool $McpPort 'play.enter' @{expectedState='stopped'}
				}
				$observation=$null;$boot='';$path=Join-Path $lane 'precedence-observation.json'
				while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds){
					if(Test-Path $path){try{$observation=P-Read $path}catch{Start-Sleep -Milliseconds 100;continue}
						P-Require ($observation.runNonce -ceq $nonce -and $observation.hostType -ceq $hostType) 'Observation belongs to another campaign.'
						if(!$boot){$boot=$observation.bootId};P-Require ($boot -ceq $observation.bootId) 'Managed runtime restarted.'
						if($observation.status -in @('Collected','Failed')){break}
					};if($owner.process.HasExited){break};Start-Sleep -Milliseconds 100
				}
				if($null -ne $observation){$entry.validation=Test-GameViewGraphicsPrecedenceEvidence $observation $lane $nonce $hostType;$entry.status=$entry.validation.status;$entry.bootId=$boot}
				else{$entry.failure='No actual managed observation was produced.'}
				if($hostType -ceq 'EditorGameView'){$null=P-Tool $McpPort 'play.exit' @{expectedState='playing'}}
			}catch{$entry.status='Failed';$entry.failure=$_.Exception.Message}finally{
				$entry.lifecycle=P-Stop $owner
				if($entry.lifecycle.forcedTermination -or $entry.lifecycle.exitCode -ne 0){$entry.status='Failed';$entry.failure+=' Host did not exit cleanly.'}
				if(Select-String -LiteralPath (Join-Path $lane 'stdout.log'),(Join-Path $lane 'stderr.log') -Pattern 'Validation Error|VUID-' -Quiet){$entry.status='Failed';$entry.failure+=' Vulkan validation error in owned host logs.'}
			}
		}
		foreach($file in $authored.Keys){P-Require ((Get-FileHash $file -Algorithm SHA256).Hash -ceq $authored[$file]) 'Preview/C# campaign changed authored inputs.'}
		P-Require ($report.lanes[0].bootId -cne $report.lanes[1].bootId) 'Editor/runtime shared a managed boot.'
		if(@($report.lanes|Where-Object status -ceq 'Failed').Count){$report.status='Failed'}elseif(@($report.lanes|Where-Object status -cne 'Passed').Count -eq 0){$report.status='Passed'}
	}catch{$report.status='Failed';$report.failure=$_.Exception.Message}
	$path=Join-Path $root 'precedence-summary.json';P-Write $path $report;return @{status=$report.status;evidence=$path}
}
Export-ModuleMember -Function Test-GameViewGraphicsRejectedImagePair,Get-GameViewGraphicsPrecedenceCases,Test-GameViewGraphicsPrecedenceEvidence,Invoke-GameViewGraphicsPrecedence
