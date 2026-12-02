#requires -Version 7.4
<#
Attach-only Scene AA selection qualification. Parent launches and owns the editor
and disposable imported copy of the original Graphics Project; this tool never
starts/closes a host or changes authored assets. Example:
 ./Invoke-WaterSceneAaSelection.ps1 -InstallRoot <Testing/Build> -FixtureRoot
 <Tests/Fixtures/Water/Graphics> -ProjectRoot <owned-copy> -OwnedProcessId <pid>
 -Port 43229 -NativeTracePath <owned-editor-stderr.log> -OutputDirectory <fresh>
 -Execute [-IncludeRoute]
No Execute: pin/validate a plan only. Requires the existing native Water opt-in.
Launch the owned Testing editor with TERRAENGINE_WATER_SCENE_AA_UI_ARCHIVE=1
to retain exact settled UI rows after the bounded RPC ring evicts them.
All timing, route visual quality and Game/Export isolation remain separate proof.
Wrong winners and missing joins are retained per point. The sweep continues
through every declared mode and returns failure after collecting the full set.
#>
[CmdletBinding()]param(
	[Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$FixtureRoot,
	[Parameter(Mandatory)][string]$ProjectRoot,[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][int]$OwnedProcessId,[Parameter(Mandatory)][string]$NativeTracePath,
	[ValidateRange(1024,65535)][int]$Port=43229,[ValidateRange(15,300)][int]$TimeoutSeconds=60,
	[switch]$IncludeRoute,[switch]$Execute
)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
foreach($name in @('WaterProbeFiles.psm1','WaterCommissioningSupport.psm1','WaterPickingSupport.psm1','WaterSceneAaSelection.psm1')){Import-Module (Join-Path $PSScriptRoot $name) -Force}
$pool=Import-Module (Join-Path $PSScriptRoot 'WaterPoolReplay.psm1') -PassThru
function Need($v,$why){if(!$v){throw $why}}
$fixture=(Resolve-Path $FixtureRoot).Path;$project=(Resolve-Path $ProjectRoot).Path;$install=(Resolve-Path $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
foreach($x in @($fixture,$project,$install,$root,$NativeTracePath)){Assert-WaterProbeNoReparseAncestor $x}
Need (!(Test-Path $root)) 'Evidence root must be fresh; failed evidence is retained'
foreach($x in @($fixture,$project,$install)){Need ($root -ine $x -and !$root.StartsWith($x.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) 'Evidence must be disjoint from authored inputs/project/install'}
Need ($project -ine (Join-Path $fixture 'Project')) 'Use a disposable original project copy'
$inventory=Read-WaterProbeJson (Join-Path $fixture 'source-files.json')
foreach($pin in $inventory.files){$a=Get-WaterProbeArtifact $fixture $pin.path;Need ($a -and $a.sha256 -ceq $pin.sha256 -and $a.bytes -ceq [string]$pin.bytes) ('Pinned fixture differs: '+$pin.path)}
$definition=Read-WaterProbeJson (Join-Path $fixture 'scene-aa.json');$sweep=Read-WaterProbeJson (Join-Path $fixture 'selection-sweep.json');$camera=Read-WaterProbeJson (Join-Path $fixture 'camera-input.json')
Need ($sweep.fixtureId -ceq 'water-graphics-picks-v1' -and $sweep.marks.Count -eq 20 -and @($sweep.marks.id|Sort-Object -Unique).Count -eq 20) 'Exactly20 unique predeclared marks required'
$scenes=@($sweep.marks.scene|Sort-Object -Unique)
foreach($scene in $scenes){$source=Get-WaterProbeArtifact (Join-Path $fixture 'Project') $scene;$copy=Get-WaterProbeArtifact $project $scene;Need ($source -and $copy -and $source.sha256 -ceq $copy.sha256) ('Disposable scene differs: '+$scene)}
$null=[IO.Directory]::CreateDirectory($root)
$summary=@{schemaVersion=1;fixtureId='water-scene-aa-selection-observer-v1';runNonce=[guid]::NewGuid().ToString('N');status='PreparedOnly';executed=$false;modeDiscovery=$null;modes=@();failure=$null;route=@();sceneClickSelection='NotExercised';gameExportIndependence='Unverified: no Game/Export mutation attempted';nativeProjectionMatrices='Unavailable: projection used only for targeting; exact native pixel winner is independently read';quality='Unverified: numeric identity and captured images do not certify visual correctness';routeGrade=$(if($IncludeRoute){'Unverified'}else{'NotRequested'})}
$nativeCache=$null
$plan=@{schemaVersion=1;runNonce=$summary.runNonce;fixture=$fixture;project=$project;install=$install;processId=$OwnedProcessId;tracePath=[IO.Path]::GetFullPath($NativeTracePath);port=$Port;includeRoute=[bool]$IncludeRoute;definition=Get-WaterProbeArtifact $fixture 'scene-aa.json';sweep=Get-WaterProbeArtifact $fixture 'selection-sweep.json';inventory=Get-WaterProbeArtifact $fixture 'source-files.json';installed=@();helpers=@()}
foreach($f in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll')){$a=Get-WaterProbeArtifact $install $f;Need ($null -ne $a) ('Missing install '+$f);$plan.installed+=,$a}
foreach($f in @('Invoke-WaterSceneAaSelection.ps1','WaterSceneAaSelection.psm1','WaterPickingSupport.psm1','WaterCommissioningSupport.psm1','WaterPoolReplay.psm1')){$plan.helpers+=,(Get-WaterProbeArtifact $PSScriptRoot $f)}
Write-WaterProbeJson (Join-Path $root 'plan.json') $plan
function Save {if($nativeCache){$summary.nativeTraceCache=Get-WaterSceneAaNativeCacheFacts $nativeCache};Write-WaterProbeJson (Join-Path $root 'summary.json') $summary}
Save;if(!$Execute){return $summary}
Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit Windows native Water opt-in required'
$owner=Get-Process -Id $OwnedProcessId;Need ($owner.Path -ieq (Join-Path $install 'Editor/TerraEngine-Editor.exe')) 'PID does not name the pinned installed editor'
$plan.processStartUtc=$owner.StartTime.ToUniversalTime().ToString('O')
Need (Test-Path -LiteralPath $NativeTracePath -PathType Leaf) 'Actual owned native stderr must exist'
$plan.nativeTraceStartLength=[string](Get-Item -LiteralPath $NativeTracePath).Length
Write-WaterProbeJson (Join-Path $root 'plan.json') $plan
$nativeCache=New-WaterSceneAaNativeCache $NativeTracePath ([long]$plan.nativeTraceStartLength)
function Rpc([string]$name,[hashtable]$arguments=@{}){
	Need (!$owner.HasExited) 'Owned editor exited'
	$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);Need ($listeners.Count -eq 1 -and $listeners[0].OwningProcess -eq $OwnedProcessId) 'Listener is not uniquely owned by expected process'
	return & $pool {param($p,$n,$a,$l) Invoke-WaterPoolTool $p $n $a $l} $Port $name $arguments (Join-Path $root 'rpc.jsonl')
}
function Wait([string]$why,[scriptblock]$body,[double]$BudgetSeconds=$TimeoutSeconds){
	$watch=[Diagnostics.Stopwatch]::StartNew();$last=''
	while($watch.Elapsed.TotalSeconds -lt $BudgetSeconds){Need (!$owner.HasExited) ('Owned process exited: '+$why);try{$value=& $body;if($value){return $value}}catch{$last=$_.Exception.Message;if($last.StartsWith('TERMINAL:') -or $last.Contains('lifecycle/view changed')){throw}};Start-Sleep -Milliseconds 50};throw ('Timeout '+$why+': '+$last)
}
function SetPose($position,$focus){return (Rpc 'scene_view.camera.set' @{position=$position;focus=$focus}).data.state}
function Canonical($xyz){return @{cell=@{x='0';y='0';z='0'};offsetMetres=@($xyz)}}
try {
	$summary.executed=$true;$summary.status='Running';Save
	$state=(Rpc 'project.state').data
	Need ($state.Contains('projectRoot') -and [IO.Path]::GetFullPath($state.projectRoot) -ieq $project) 'Actual editor project root is not the pinned disposable project'
	$null=Wait 'ordinary imports settled' {$v=(Rpc 'project.state').data;if(!$v.assetImportsActive){$v}}
	$null=Rpc 'scene.open' @{path=$scenes[0]}
	$null=Wait 'original scene open' {$v=(Rpc 'project.state').data;if(([string]$v.activeScenePath).Replace('\','/').EndsWith($scenes[0].Substring(7),[StringComparison]::Ordinal)){$v}}
	$initial=Wait 'actual Scene owner discovery' {$g=(Rpc 'scene_view.graphics.get').data;if([uint64]$g.view.lifetimeGeneration -gt 0){$g}}
	$modes=Get-WaterSceneAaModes $initial $definition;$summary.modeDiscovery=$initial
	$summary.modes=@($modes|ForEach-Object {@{mode=$_;status='NotAttempted';expectedPickCount=20;scenes=@();marks=@();failure=$null}});Save
	foreach($row in $summary.modes){
		$mode=$row.mode;$row.status='Running';Save
		try {
		foreach($scene in $scenes){
			try {
			$null=Rpc 'scene.open' @{path=$scene};$null=Wait 'exact scene settled' {$v=(Rpc 'project.state').data;if(!$v.assetImportsActive -and ([string]$v.activeScenePath).Replace('\','/').EndsWith($scene.Substring(7),[StringComparison]::Ordinal)){$v}}
			$null=Rpc 'scene_view.trace.start'
			# Ensure the final pose has a real new sequence even if already equal.
			$other=Canonical @(.125,4.5,8);$null=SetPose $other $camera.focus;$pose=SetPose $camera.canonicalPosition $camera.focus;$sequence=[string]$pose.queuedPoseSequence
			$g=(Rpc 'scene_view.graphics.get').data;Need ($g.spatialModeMask -eq $initial.spatialModeMask) 'Advertised Scene mode set changed during run'
			$receipt=(Rpc 'scene_view.graphics.request' @{lifecycle=$g.lifecycle;view=$g.view;baseRevision=$g.revision;values=@(@{id=64;value=[uint32]$mode.aaMode})}).data.receipt
			$applied=Wait 'actual AA applied' {$r=(Rpc 'scene_view.graphics.receipt' @{graphicsRequestId=$receipt.graphicsRequestId}).data.receipt;$current=(Rpc 'scene_view.graphics.get').data;if(Test-WaterSceneAaApplied $current $r $mode.aaMode $initial){@{receipt=$r;graphics=$current}}}
			$capture=Wait 'completed native Scene image extent' {$v=Rpc 'scene_view.capture' @{freshness='latestCompleted';imageStage='composited'};$c=$v.data;if($c.backendReadback -and !$c.deterministicFallback -and !$c.backendTarget.dedicatedCaptureTarget -and [uint64]$c.frameId -ge [uint64]$applied.receipt.appliedFrameId){$v}}
			$width=[int]$capture.data.backendTarget.sourceWidth;$height=[int]$capture.data.backendTarget.sourceHeight
			$view=(Rpc 'scene_view.state').data.state;Need ($view.projection -ceq 'perspective' -and [double]$view.camera.fieldOfViewDegrees -eq [double]$camera.verticalFovDegrees) 'Actual targeting projection differs from original camera'
			$sceneTag=[IO.Path]::GetFileNameWithoutExtension($scene);$prefix=$mode.label+'-'+$sceneTag
			if($capture.images.Count -eq 1){[IO.File]::WriteAllBytes((Join-Path $root ($prefix+'.png')),[Convert]::FromBase64String($capture.images[0].data))}
			$row.scenes+=,@{scene=$scene;poseSequence=$sequence;aa=$applied;capture=$capture.data;targetingState=$view;extent=@($width,$height)}
			foreach($mark in @($sweep.marks|Where-Object scene -CEQ $scene)){
				$entry=@{id=$mark.id;scene=$scene;expectedId=$mark.expectedId;expectedDomain=$mark.expectedDomain;targetingPoint=$mark.positionMetres;nativePixel=$null;extent=@($width,$height);pick=$null;join=$null;attempts=@();status='FailedOrUnavailable';failure=$null}
				$attempts=@();$pick=$null;$joined=$null;$markClock=[Diagnostics.Stopwatch]::StartNew()
				try {
				$pixel=Get-WaterCommissionProjection $view $mark.positionMetres $width $height;$entry.nativePixel=$pixel;Need ($null -ne $pixel) ('Predeclared target outside actual extent: '+$mark.id)
				$case=@{id=$mark.id;expectedId=$mark.expectedId;expectedKind=$(if($mark.expectedDomain -ceq 'WaterBody'){'Water'}else{'Mesh'})};$prior=0UL;$joined=$null;$attempts=@()
				for($attempt=1;$attempt -le 4 -and !$joined;++$attempt){
					$attemptRow=@{attempt=$attempt;readiness=$null;pick=$null;joined=$false;status='Running';failure=$null;traceArtifact=$null;nativeCache=$null};$attempts+=,$attemptRow
					# Require new actual completed presentation after this observation.
					# An old sample must not authorize picks during acquire timeouts.
					$before=(Rpc 'scene_view.trace.get' @{limit=1024}).data.trace
					$beforeSerial=0UL;foreach($event in $before.events){$beforeSerial=[Math]::Max($beforeSerial,[uint64]$event.submissionSerial)}
					$attemptRow.readiness=Wait ('new completed Scene UI before pick '+$mark.id) {
						$page=(Rpc 'scene_view.trace.get' @{limit=1024}).data.trace
						Get-WaterSceneAaCompletedUiReceipt $page $sequence $applied.graphics $mode $width $height $beforeSerial
					} ([Math]::Max(0,$TimeoutSeconds-$markClock.Elapsed.TotalSeconds))
					$null=Rpc 'renderer.virtualGeometry.authoritativePick' @{viewType='Scene';pixel=$pixel;request=$true;capture=$false}
					$pick=Wait ('fresh numeric pick '+$mark.id) {$a=(Rpc 'renderer.virtualGeometry.authoritativePick' @{viewType='Scene';pixel=$pixel;request=$false;capture=$false}).data.authoritative;if($a.status -ceq 'Ready' -and !$a.captureTarget -and ($a.pixel -join ',') -ceq ($pixel -join ',') -and [uint64]$a.pick.frameId -gt $prior -and [uint64]$a.pick.frameId -ge [uint64]$applied.receipt.appliedFrameId){$a.pick}} ([Math]::Max(0,$TimeoutSeconds-$markClock.Elapsed.TotalSeconds))
					$attemptRow.pick=$pick;$entry.pick=$pick;$prior=[uint64]$pick.frameId
					# Even an undisplayed wrong winner is retained and rejected. Retry
					# is only for missing presentation evidence, never association.
					$null=Assert-WaterPickEnvelope $pick $case
					$deadline=[datetime]::UtcNow.AddSeconds([Math]::Max(0,$TimeoutSeconds-$markClock.Elapsed.TotalSeconds))
					do{
						$liveTrace=(Rpc 'scene_view.trace.get' @{limit=1024}).data.trace
						$native=Read-WaterSceneAaNativeFrame $nativeCache ([string]$pick.frameId)
						$trace=Merge-WaterSceneAaArchivedTrace $liveTrace $native ([string]$pick.frameId)
						$joined=Find-WaterSceneAaPickJoin $trace $native $pick $sequence $applied.graphics $mode $width $height
						$newer=@($trace.events|ForEach-Object {$_.samples}|Where-Object {$_.sampledByAcceptedUiSubmit -and $_.content -and [string]$_.content.poseSequence -ceq $sequence -and [uint64]$_.content.frameId -gt [uint64]$pick.frameId})
						if($joined -or $newer.Count){break};Start-Sleep -Milliseconds 25
					}while([datetime]::UtcNow -lt $deadline)
					$tag=$prefix+'-'+$mark.id+'-'+$attempt;Write-WaterProbeJson (Join-Path $root ($tag+'-trace.json')) $trace
					$attemptRow.joined=[bool]$joined;$attemptRow.status=$(if($joined){'ExactFrameJoined'}else{'UnjoinedExactFrame'});$attemptRow.traceArtifact=Get-WaterProbeArtifact $root ($tag+'-trace.json');$attemptRow.nativeCache=Get-WaterSceneAaNativeCacheFacts $nativeCache;$entry.join=$joined
				}
				Need ($null -ne $joined) ('Exact sampled/native/fence join unavailable: '+$mode.label+'/'+$mark.id)
				$after=(Rpc 'scene_view.state').data.state;Need ([string]$after.queuedPoseSequence -ceq $sequence) 'Pose changed during selection readback'
				# Preserve the actual winner and exact native/UI/fence join BEFORE
				# checking the declared association. A wrong winner is never retried
				# until a favorable object appears or hidden by the next AA mode.
				$null=Assert-WaterPickEnvelope $pick $case
				$entry.status='ObservedExpectedNativePixelWinner'
				}catch{
					$entry.failure=$_.Exception.Message
					$entry.status=$(if($entry.failure.StartsWith('Wrong native winner')){'RejectedNativeWinner'}else{'FailedOrUnavailable'})
					foreach($a in @($attempts|Where-Object status -CEQ 'Running')){$a.status='FailedOrUnavailable';$a.failure=$entry.failure}
				}finally{
					$entry.attempts=$attempts;$row.marks+=,$entry
					Write-WaterProbeJson (Join-Path $root ($mode.label+'-'+$sceneTag+'-'+$mark.id+'-result.json')) $entry;Save
				}
			}
			}catch{
				$failure=$_.Exception.Message;$row.scenes+=,@{scene=$scene;status='FailedOrUnavailable';failure=$failure}
				foreach($mark in @($sweep.marks|Where-Object scene -CEQ $scene)){
					if(!@($row.marks|Where-Object id -CEQ $mark.id).Count){$row.marks+=,@{id=$mark.id;scene=$scene;status='FailedOrUnavailable';failure=('Scene setup: '+$failure);attempts=@();pick=$null;join=$null}}
				};Save
			}finally{try{$null=Rpc 'scene_view.trace.stop'}catch{}}
		}
		$row.outcome=Get-WaterSceneAaSweepOutcome $row.marks @($sweep.marks.id)
		$row.status=$(if($row.outcome.complete){'ObservedAll20NumericWinners'}else{'FailedOrUnavailable'})
		if(!$row.outcome.complete){$row.failure='One or more predeclared marks failed; every actual result is retained.'};Save
		if($IncludeRoute){
			# Timed submissions do not guarantee every pose was consumed at60Hz.
			# Keep all returned queue sequences and raw native traces, and report
			# missing route/underwater-effect coverage instead of inventing it.
			$route=@((Read-WaterProbeJson (Join-Path $fixture 'camera-routes.json')).routes|Where-Object id -CEQ 'waterline-exits')[0]
			$null=Rpc 'scene.open' @{path='Assets/Scenes/GraphicsWet.tescene'}
			$null=Wait 'route exact original scene' {$v=(Rpc 'project.state').data;if(!$v.assetImportsActive -and ([string]$v.activeScenePath).Replace('\','/').EndsWith('Scenes/GraphicsWet.tescene',[StringComparison]::Ordinal)){$v}}
			$g=(Rpc 'scene_view.graphics.get').data
			$routeReceipt=(Rpc 'scene_view.graphics.request' @{lifecycle=$g.lifecycle;view=$g.view;baseRevision=$g.revision;values=@(@{id=64;value=[uint32]$mode.aaMode})}).data.receipt
			$routeApplied=Wait 'route mode applied' {$r=(Rpc 'scene_view.graphics.receipt' @{graphicsRequestId=$routeReceipt.graphicsRequestId}).data.receipt;$current=(Rpc 'scene_view.graphics.get').data;if(Test-WaterSceneAaApplied $current $r $mode.aaMode $initial){@{receipt=$r;graphics=$current}}}
			$null=Rpc 'scene_view.trace.start';$clock=[Diagnostics.Stopwatch]::StartNew();$submitted=@();$pages=@()
			foreach($step in $route.poses){$due=[double]$step.relativeSeconds;while($clock.Elapsed.TotalSeconds -lt $due){Start-Sleep -Milliseconds 1};$reply=SetPose (Canonical $step.positionMetres) (Canonical $step.focusMetres);$submission=@{inputIndex=$step.inputIndex;requestedSeconds=$due;actualSubmitSeconds=$clock.Elapsed.TotalSeconds;poseSequence=$reply.queuedPoseSequence};$submitted+=,$submission;[IO.File]::AppendAllText((Join-Path $root ($mode.label+'-route-submissions.jsonl')),(($submission|ConvertTo-Json -Compress)+"`n"));if($step.inputIndex%60 -eq 0){$page=(Rpc 'scene_view.trace.get' @{limit=1024}).data.trace;$pages+=,$page;Write-WaterProbeJson (Join-Path $root ($mode.label+'-route-page-'+$step.inputIndex+'.json')) $page}}
			$pages+=,(Rpc 'scene_view.trace.get' @{limit=1024}).data.trace;$null=Rpc 'scene_view.trace.stop'
			$tag=$mode.label+'-route';Write-WaterProbeJson (Join-Path $root ($tag+'.json')) @{submitted=$submitted;aa=$routeApplied;tracePages=$pages;actualDurationSeconds=$clock.Elapsed.TotalSeconds}
			$summary.route+=,@{mode=$mode.aaMode;submittedCount=$submitted.Count;inputSeconds=$route.durationSeconds;actualSeconds=$clock.Elapsed.TotalSeconds;artifact=Get-WaterProbeArtifact $root ($tag+'.json');status='Unverified';reason='Timed queued poses retained; exact every-pose native/underwater/visual route acceptance is not certified'};Save
		}
		}catch{$row.status='FailedOrUnavailable';$row.failure=$_.Exception.Message;Save}
	}
	$failedModes=@($summary.modes|Where-Object status -CNE 'ObservedAll20NumericWinners')
	if($failedModes.Count){$summary.status='FailedOrUnavailable';$summary.failure='AA modes with failed or missing exact selections: '+(($failedModes|ForEach-Object {$_.mode.label}) -join ', ');Save;throw $summary.failure}
	$summary.status='ObservedAdvertisedSceneAaNumericSelection';Save
}catch{$summary.status='FailedOrUnavailable';$summary.failure=$_.Exception.Message;foreach($failed in @($summary.modes|Where-Object status -CEQ 'Running')){$failed.status='FailedOrUnavailable';$failed.failure=$summary.failure};Save;throw}
finally{Save}
return $summary
