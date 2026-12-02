#requires -Version 7.4
<#
Commissioning capture ONLY. Requires explicit Execute + native opt-in. No result
is final Water acceptance, picking, temporal, performance or adapter qualification.
Run against the Testing install after compiling the Water surface foundation.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$SourceProjectRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][string]$ExpectedAdapterName,
	[ValidatePattern('^$|^[a-f0-9]{32}$')][string]$AdapterUuid='',
	[ValidateSet('Hidden','Foreground')][string]$WindowMode='Hidden',
	[ValidateRange(1024,65535)][int]$Port=18876,
	[ValidateRange(15,600)][int]$TimeoutSeconds=120,
	[string[]]$WaterShaderRelativePaths=@('Editor/Shaders/Water/WaterSurface.mesh.spv','Editor/Shaders/Water/WaterSurface.frag.spv'),
	[switch]$VulkanValidation,[switch]$Execute,[switch]$Describe
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if($Describe){@{scope='CommissioningCaptureOnly';nativeExecution='NotStarted';requires=@('Explicit Execute and TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1','Installed editor/engine/Water shaders','Fresh owned project/evidence directory and free MCP port','Desktop supporting normal native Scene output','Expected GPU name; native UUID remains unverified unless actual emitted proof exists');acceptanceStatus='Unverified';selectsAdapter=$false}|ConvertTo-Json -Depth 8;return}
if(!$Execute -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1'){throw 'Native launch requires -Execute and TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1'}
if(!$IsWindows){throw 'Commissioning wrapper requires the normal Windows editor/MCP and PNG decoder'}
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterCommissioningSupport.psm1') -Force
$work=[IO.Path]::GetFullPath($OutputDirectory);$install=[IO.Path]::GetFullPath($InstallRoot);$source=[IO.Path]::GetFullPath($SourceProjectRoot)
function Below($A,$B){$A.StartsWith($B.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)}
if(Test-Path -LiteralPath $work){throw 'OutputDirectory must be fresh'}
foreach($other in @($install,$source)){if($work -ieq $other -or (Below $work $other) -or (Below $other $work)){throw 'Source/install/evidence ownership must be disjoint'}}
foreach($path in @($work,$source,$install)){Assert-WaterProbeNoReparseAncestor $path}
$required=@('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll')+$WaterShaderRelativePaths;$installed=@()
foreach($relative in $required){$a=Get-WaterProbeArtifact $install $relative;if(!$a){throw "Missing installed prerequisite $relative"};$installed+=,$a}
if(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue){throw 'MCP port is already owned'}
$null=[IO.Directory]::CreateDirectory($work);$project=Join-Path $work 'project';$null=[IO.Directory]::CreateDirectory($project)
foreach($file in Get-ChildItem -LiteralPath $source -Recurse -Force){if($file.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Source project contains a reparse point'}}
Get-ChildItem -LiteralPath $source -Force | Copy-Item -Destination $project -Recurse
$users=Join-Path $install 'Editor/Project/Templates/UserSettings';if(Test-Path -LiteralPath $users){Copy-Item -LiteralPath $users -Destination (Join-Path $project 'UserSettings') -Recurse}
$variantProof=Get-WaterCommissionVariantProof $project
$sceneRoot=Join-Path $project 'Assets/Scenes';$cutout=Read-WaterProbeJson (Join-Path $sceneRoot 'EarlyWater-CutoutWitness.tescene')
($cutout.objects|Where-Object uuid -ceq 'be000000000000000000000000000001').components.WaterBodyComponent.active=$false
$cutout.name='Commissioning Bare Cutout Disabled Reference';Write-WaterProbeJson (Join-Path $sceneRoot 'Commission-Cutout-Disabled.tescene') $cutout
$plan=Read-WaterProbeJson (Join-Path $project 'view-camera-plan.json');$marks=(Read-WaterProbeJson (Join-Path $project 'probe-world-marks.json')).marks
$prefs=Join-Path $work 'editor-preferences.json'
Write-WaterProbeJson $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=[bool]$VulkanValidation;renderDebugDiagnostics=$true}
$summary=@{schemaVersion=1;scope='WaterSurfaceCommissioningOnly';runNonce=[guid]::NewGuid().ToString('N');acceptanceStatus='Unverified';commissioningCaptureStatus='NotStarted';nativePicking='NotExercised';nativeTemporal='NotExercised';normalRuntimeExport='NotExercised';windowModeRequested=$WindowMode;adapter=@{expectedName=$ExpectedAdapterName;requestedVulkanUuid=$AdapterUuid;selectionMechanism=$(if ($AdapterUuid) {'Testing Vulkan UUID selection'} else {'Automatic Vulkan device scoring'});uuidVerified=$false};installed=$installed;authoredVariantProof=$variantProof;captures=@();comparisons=@();missing=@('Exact native Water consumed-body/stage evidence','Final foundation acceptance','Native Vulkan UUID selection/admission');failure=$null}
$process=$null;$outStream=$null;$errStream=$null;$outTask=$null;$errTask=$null
$stdout=Join-Path $work 'editor.stdout.log';$stderr=Join-Path $work 'editor.stderr.log'
function Tool([string]$Name,[hashtable]$Arguments=@{}){
	$request=@{jsonrpc='2.0';id=[guid]::NewGuid().ToString('N');method='tools/call';params=@{name=$Name;arguments=$Arguments}}
	$reply=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' -Body ($request|ConvertTo-Json -Depth 40 -Compress) -TimeoutSec 20
	if($reply.PSObject.Properties['error']){throw "MCP $Name returned JSON-RPC error"}
	$text=@($reply.result.content|Where-Object type -eq 'text');if($text.Count -ne 1){throw 'Missing unique MCP envelope'};$envelope=$text[0].text|ConvertFrom-Json -AsHashtable -Depth 100
	# Persist real metadata and errors, but never dump image base64 to logs.
	[IO.File]::AppendAllText((Join-Path $work 'rpc-metadata.jsonl'),((@{name=$Name;arguments=$Arguments;envelope=$envelope}|ConvertTo-Json -Depth 100 -Compress)+"`n"))
	if(!$envelope.ok){throw "$Name : $($envelope.message)"}
	return @{data=$envelope.data;images=@($reply.result.content|Where-Object type -eq 'image')}
}
function Wait([string]$Name,[scriptblock]$Check){
	$timer=[Diagnostics.Stopwatch]::StartNew();$last=''
	do{if($process.HasExited){throw "Editor exited during $Name"};try{$v=&$Check;if($v){return $v}}catch{$last=$_.Exception.Message};Start-Sleep -Milliseconds 150}while($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds)
	throw "Timed out: $Name. $last"
}
try{
	$start=[Diagnostics.ProcessStartInfo]::new((Join-Path $install 'Editor/TerraEngine-Editor.exe'));$start.WorkingDirectory=Join-Path $install 'Editor';$start.UseShellExecute=$false;$start.CreateNoWindow=$true
	$start.WindowStyle=if($WindowMode -ceq 'Foreground'){[Diagnostics.ProcessWindowStyle]::Normal}else{[Diagnostics.ProcessWindowStyle]::Hidden}
	$start.ArgumentList.Add('--project');$start.ArgumentList.Add($project);$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
	$start.Environment['TERRAENGINE_EDITOR_PREFS_SESSION_PATH']=$prefs;$start.Environment['TERRAENGINE_SUPPRESS_PROJECT_RECENTS']='1'
	if($AdapterUuid){$start.Environment['TERRAENGINE_WATER_VULKAN_UUID']=$AdapterUuid}
	$process=[Diagnostics.Process]::Start($start);$summary.processId=$process.Id
	$outStream=[IO.FileStream]::new($stdout,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
	$errStream=[IO.FileStream]::new($stderr,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
	$outTask=$process.StandardOutput.BaseStream.CopyToAsync($outStream);$errTask=$process.StandardError.BaseStream.CopyToAsync($errStream)
	$null=Wait 'owned MCP listener' {$l=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);$l.Count -eq 1 -and $l[0].OwningProcess -eq $process.Id}
	$null=Wait 'initial project and imports' {$s=(Tool 'project.state').data;if($s.activeScenePath -and !$s.assetImportsActive){$s}}
	# Exercise the real ordinary import path; no manufactured cooked asset input.
	foreach($asset in Get-ChildItem -LiteralPath (Join-Path $project 'Assets') -File|Where-Object Extension -in @('.obj','.tmat')){$null=Tool 'asset.import' @{path=('Assets/'+$asset.Name);force=$false}}
	$cooked=Join-Path $project 'Build/Assets'
	$null=Wait 'settled original source imports' {
		$s=(Tool 'project.state').data
		if(!$s.assetImportsActive -and (Test-Path -LiteralPath $cooked) -and
			@(Get-ChildItem -LiteralPath $cooked -Filter '*.temf' -File).Count -eq 4){$s}
	}
	$selected=Wait 'actual selected GPU log' {
		$stream=[IO.File]::Open($stdout,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
		$reader=[IO.StreamReader]::new($stream)
		try {
			($reader.ReadToEnd() -split '\r?\n') |
				Where-Object { $_.Contains('Selected GPU: '+$ExpectedAdapterName,[StringComparison]::Ordinal) } |
				Select-Object -First 1
		} finally { $reader.Dispose() }
	}
	$summary.adapter.selectedNameLog=$selected
	$cases=@(@{id='enabled';scene='EarlyWater.tescene'},@{id='disabled';scene='EarlyWater-Disabled.tescene'},@{id='no-water';scene='OpaquePreparationOnly.tescene'},@{id='cutout-enabled';scene='EarlyWater-CutoutWitness.tescene'},@{id='cutout-disabled';scene='Commission-Cutout-Disabled.tescene'})
	$lastFrame=0UL
	foreach($case in $cases){
		$state=(Tool 'project.state').data;if($state.sceneDirty){$null=Tool 'scene.save' @{}}
		$null=Tool 'scene.open' @{path=('Assets/Scenes/'+$case.scene)}
		$state=Wait 'exact opened scene/import settlement' {$s=(Tool 'project.state').data;if(!$s.assetImportsActive -and ([string]$s.activeScenePath).Replace('\','/').EndsWith('Scenes/'+$case.scene,[StringComparison]::Ordinal)){$s}}
		$traceAvailable=$true;try{$null=Tool 'scene_view.trace.start'}catch{$traceAvailable=$false}
		# Reserve a new final pose sequence even when the previous case used the
		# same camera, without claiming that camera.set itself rendered a frame.
		$intermediate=Read-WaterProbeJson (Join-Path $project 'view-camera-plan.json');$intermediate.canonicalPosition.offsetMetres[0]=0.125
		$null=Tool 'scene_view.camera.set' @{position=$intermediate.canonicalPosition;focus=$plan.focus}
		$camera=(Tool 'scene_view.camera.set' @{position=$plan.canonicalPosition;focus=$plan.focus}).data.state
		$pose=[string]$camera.queuedPoseSequence
		$graphics=Wait 'registered Scene graphics' {$s=(Tool 'scene_view.graphics.get').data;if([uint64]$s.view.lifetimeGeneration -gt 0){$s}}
		$req=(Tool 'scene_view.graphics.request' @{lifecycle=$graphics.lifecycle;view=$graphics.view;baseRevision=$graphics.revision;values=@(@{id=64;value=0})}).data.receipt
		$receipt=Wait 'AA Off applied' {$r=(Tool 'scene_view.graphics.receipt' @{graphicsRequestId=$req.graphicsRequestId}).data.receipt;$s=(Tool 'scene_view.graphics.get').data;if($r.reason -ne 0){throw $r.detail};if([uint64]$r.appliedFrameId -gt 0 -and ($s.effective.values|Where-Object id -eq 64).value -eq 0){$r}}
		$cameraBefore=(Tool 'scene_view.state').data.state
		$capture=Wait 'native Scene legacy output, no resampling/fallback' {$r=Tool 'scene_view.capture' @{freshness='latestCompleted';imageStage='legacy';includeOverlays=$false};$c=$r.data;if($c.backendReadback -and !$c.deterministicFallback -and $c.backendTarget -and !$c.backendTarget.dedicatedCaptureTarget -and $c.sourceKind -ceq 'scene_view' -and [uint64]$c.frameId -gt $lastFrame -and [uint64]$c.frameId -ge [uint64]$receipt.appliedFrameId -and $c.width -eq $c.backendTarget.sourceWidth -and $c.height -eq $c.backendTarget.sourceHeight -and $r.images.Count -eq 1){$r}}
		$cap=$capture.data;$lastFrame=[uint64]$cap.frameId;$image=Join-Path $work ($case.id+'.png');[IO.File]::WriteAllBytes($image,[Convert]::FromBase64String($capture.images[0].data))
		$cameraAfter=(Tool 'scene_view.state').data.state;$poseJoin=$null;$trace=$null
		if($traceAvailable){try{$trace=(Tool 'scene_view.trace.get' @{afterSequence='0';limit=1024}).data.trace;$poseJoin=Find-WaterCommissionPoseJoin $trace $cap $pose;Write-WaterProbeJson (Join-Path $work ($case.id+'-trace.json')) $trace}catch{$traceAvailable=$false}}
		$component=$null;$componentReason=$null;if($case.id -cne 'no-water'){try{$component=(Tool 'component.get' @{object='be000000000000000000000000000001';component='WaterBodyComponent'}).data}catch{$componentReason=$_.Exception.Message}}
		$row=@{id=$case.id;scene=('Assets/Scenes/'+$case.scene);sceneSourceSha256=(Get-FileHash (Join-Path $sceneRoot $case.scene) -Algorithm SHA256).Hash.ToLowerInvariant();liveProjectState=$state;liveComponent=$component;liveComponentReadFailure=$componentReason;aaReceipt=$receipt;requestedPoseSequence=$pose;cameraBefore=$cameraBefore;cameraAfter=$cameraAfter;cameraInputsStable=((ConvertTo-Json $cameraBefore.camera -Depth 30 -Compress) -ceq (ConvertTo-Json $cameraAfter.camera -Depth 30 -Compress) -and $cameraBefore.projection -ceq $cameraAfter.projection);capture=$cap;png=@{path=($case.id+'.png');sha256=(Get-FileHash $image -Algorithm SHA256).Hash.ToLowerInvariant()};exactPoseTraceJoin=$poseJoin;nativeSceneBodyContentProof='Unverified';acceptanceStatus='Unverified'}
		$summary.captures+=,$row;Write-WaterProbeJson (Join-Path $work ($case.id+'-capture.json')) $row
		Write-Output "$($case.id): native Scene frame=$($cap.frameId), target=$($cap.backendTarget.targetGeneration), extent=$($cap.width)x$($cap.height), poseJoined=$($null -ne $poseJoin)"
	}
	foreach($pair in @(@{before='disabled';after='enabled';marks=@($marks|Where-Object {$_.id.StartsWith('wet-') -or $_.id.StartsWith('foreground-')})},@{before='no-water';after='disabled';marks=@()},@{before='cutout-disabled';after='cutout-enabled';marks=@($marks|Where-Object {$_.id.StartsWith('bare-hole-')})})){
		$a=$summary.captures|Where-Object id -ceq $pair.before;$b=$summary.captures|Where-Object id -ceq $pair.after
		$metric=Compare-WaterCommissionRgb (Join-Path $work $a.png.path) (Join-Path $work $b.png.path) $a.cameraAfter $b.cameraAfter $a.capture $b.capture $pair.marks
		$summary.comparisons+=@{before=$pair.before;after=$pair.after;metric=$metric;sourceRelation='Checked authored variant; no generic image relabeling';matchedNativeReferenceStatus=$(if($a.exactPoseTraceJoin -and $b.exactPoseTraceJoin -and $a.cameraInputsStable -and $b.cameraInputsStable -and $metric.status -ceq 'Measured'){'PoseAndCaptureInputsJoined'}else{'Unverified'});exactBothPoseTraces=($null -ne $a.exactPoseTraceJoin -and $null -ne $b.exactPoseTraceJoin);acceptanceStatus='Unverified'}
	}
	foreach($captureRow in $summary.captures){if(!$captureRow.exactPoseTraceJoin){$summary.missing+=('Exact captured native pose trace: '+$captureRow.id)};if(!$captureRow.cameraInputsStable){$summary.missing+=('Stable camera during capture: '+$captureRow.id)}}
	$summary.commissioningCaptureStatus='Captured'
}catch{$summary.failure=$_.Exception.Message;$summary.commissioningCaptureStatus='Incomplete'}
finally{
	if($process){if(!$process.HasExited){$null=$process.CloseMainWindow();if(!$process.WaitForExit(8000)){$summary.forcedOwnedProcessTermination=$true;$process.Kill($true);$process.WaitForExit()}};$summary.editorExitCode=$process.ExitCode}
	if($outTask){$null=$outTask.GetAwaiter().GetResult()};if($errTask){$null=$errTask.GetAwaiter().GetResult()};if($outStream){$outStream.Dispose()};if($errStream){$errStream.Dispose()}
	$summary.validation=@{requested=[bool]$VulkanValidation;enabledLogObserved=([IO.File]::Exists($stdout) -and [bool](Select-String -LiteralPath $stdout -Pattern '\[VulkanValidation\].*callbackInstalled=true' -Quiet));errorLogObserved=([IO.File]::Exists($stdout) -and [bool](Select-String -LiteralPath $stdout,$stderr -Pattern 'Validation Error|VUID-' -Quiet))}
	$summary.installedBytesUnchanged=$true;foreach($expected in $installed){$actual=Get-WaterProbeArtifact $install $expected.path;if(!$actual -or $actual.sha256 -cne $expected.sha256){$summary.installedBytesUnchanged=$false}}
	Write-WaterProbeJson (Join-Path $work 'commissioning-summary.json') $summary
}
Write-Output (Join-Path $work 'commissioning-summary.json')
if($summary.commissioningCaptureStatus -cne 'Captured' -or !$summary.installedBytesUnchanged -or $summary.validation.errorLogObserved -or ($VulkanValidation -and !$summary.validation.enabledLogObserved)){exit 2}
