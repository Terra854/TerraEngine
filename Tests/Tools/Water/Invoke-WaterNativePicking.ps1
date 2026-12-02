#requires -Version 7.4
<#
Numeric native picking smoke. Reuses the existing installed mesh-MSAA
MCP workflow and the original authored Water project, copied to a disposable run.
No launch unless Execute and the existing Water native opt-in are both explicit.
#>
[CmdletBinding()]
param(
	[string]$InstallRoot='out/build/Testing/Build',
	[string]$SourceProjectRoot=(Join-Path $PSScriptRoot '../../Fixtures/Water/EarlyRendererProbe/Project'),
	[Parameter(Mandatory)][string]$OutputDirectory,
	[ValidateRange(1024,65535)][int]$Port=43229,
	[ValidateRange(15,300)][int]$TimeoutSeconds=60,
	[switch]$VulkanValidation,[switch]$Execute
)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterPickingSupport.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterCommissioningSupport.psm1') -Force
$source=[IO.Path]::GetFullPath($SourceProjectRoot);$work=[IO.Path]::GetFullPath($OutputDirectory);$install=[IO.Path]::GetFullPath($InstallRoot)
if(Test-Path -LiteralPath $work){throw 'Evidence directory must be fresh; failed runs are preserved'}
foreach($path in @($source,$work,$install)){Assert-WaterProbeNoReparseAncestor $path}
foreach($base in @($source,$install)){if($work.StartsWith($base.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){throw 'Evidence must be outside source project/install'}}
$marks=(Read-WaterProbeJson (Join-Path $source 'probe-world-marks.json')).marks;$cases=Get-WaterPickCases $marks
$plan=Read-WaterProbeJson (Join-Path $source 'view-camera-plan.json')
$null=[IO.Directory]::CreateDirectory($work)
$summary=@{schemaVersion=1;scope='NativeSceneMsaa4NumericPickSmoke';runNonce=[guid]::NewGuid().ToString('N');status='PreparedOnly';executed=$false;cases=$cases;results=@();edgeSampleZero=@{status='Unverified';reason='Missing exact mixed-coverage rows from the native observer'};edgeColorDepth=@{status='Unverified';reason='Missing mixed-coverage rows with meaningful HDR and depth contrast'};sceneClickSelection='NotExercised';temporal='NotExercised';performance='NotExercised';failure=$null}
$summary.sourceFiles=@(Get-ChildItem -LiteralPath $source -Recurse -File|Sort-Object FullName|ForEach-Object {@{path=[IO.Path]::GetRelativePath($source,$_.FullName);sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}})
$summary.authoredVariantProof=Get-WaterCommissionVariantProof $source
Write-WaterProbeJson (Join-Path $work 'summary.json') $summary
if(!$Execute){Write-Output "Prepared numeric pick plan only: $work";return}
if(!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1'){throw 'Execution needs Windows and TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1'}
$editor=Join-Path $install 'Editor';$required=@('TerraEngine-Editor.exe','TerraEngine.dll','Shaders/Water/WaterSurface.mesh.spv','Shaders/Water/WaterSurface.frag.spv')
$summary.installed=@();foreach($relative in $required){$file=Join-Path $editor $relative;if(!(Test-Path -LiteralPath $file -PathType Leaf)){throw "Missing installed prerequisite $relative"};$summary.installed+=@{path=$relative;sha256=(Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()}}
$summary.installedShaderTree=@(Get-ChildItem -LiteralPath (Join-Path $editor 'Shaders') -Recurse -File|Where-Object Extension -in @('.spv','.tspf')|Sort-Object FullName|ForEach-Object {@{path=[IO.Path]::GetRelativePath($editor,$_.FullName);sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}})
if(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue){throw 'MCP port already owned'}
$project=Join-Path $work 'project';$null=[IO.Directory]::CreateDirectory($project)
foreach($file in Get-ChildItem -LiteralPath $source -Recurse -Force){if($file.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Source project contains reparse point'}}
Get-ChildItem -LiteralPath $source -Force|Copy-Item -Destination $project -Recurse
$users=Join-Path $editor 'Project/Templates/UserSettings';if(Test-Path -LiteralPath $users){Copy-Item -LiteralPath $users -Destination (Join-Path $project 'UserSettings') -Recurse}
$prefs=Join-Path $work 'preferences.json';Write-WaterProbeJson $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=[bool]$VulkanValidation;renderDebugDiagnostics=$true}
$p=$null;$processStart=$null;$stdout=Join-Path $work 'editor.stdout.log';$stderr=Join-Path $work 'editor.stderr.log'
function Tool([string]$Name,[hashtable]$Arguments=@{}){
	$request=@{jsonrpc='2.0';id=[guid]::NewGuid().ToString('N');method='tools/call';params=@{name=$Name;arguments=$Arguments}}
	$reply=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' -Body ($request|ConvertTo-Json -Depth 40 -Compress) -TimeoutSec 15
	if($reply.PSObject.Properties['error']){throw "MCP $Name error"};$text=@($reply.result.content|Where-Object type -eq 'text');if($text.Count -ne 1){throw 'Missing unique MCP envelope'}
	$envelope=$text[0].text|ConvertFrom-Json -AsHashtable -Depth 100
	[IO.File]::AppendAllText((Join-Path $work 'rpc-metadata.jsonl'),((@{name=$Name;arguments=$Arguments;envelope=$envelope}|ConvertTo-Json -Depth 100 -Compress)+"`n"))
	if(!$envelope.ok){throw "$Name : $($envelope.message)"};return @{data=$envelope.data;images=@($reply.result.content|Where-Object type -eq 'image')}
}
function Wait([string]$Name,[scriptblock]$Check){
	$watch=[Diagnostics.Stopwatch]::StartNew();$last=''
	while($watch.Elapsed.TotalSeconds -lt $TimeoutSeconds){if($p.HasExited){throw "Owned editor exited during $Name"};try{$value=& $Check;if($value){return $value}}catch{$last=$_.Exception.Message;if($last.StartsWith('TERMINAL:')){throw}};Start-Sleep -Milliseconds 125}
	throw "Timeout $Name : $last"
}
try {
	$p=Start-Process -FilePath (Join-Path $editor 'TerraEngine-Editor.exe') -WorkingDirectory $editor -ArgumentList ('--project "'+$project+'"') -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr -Environment @{TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'}
	$processStart=$p.StartTime.ToUniversalTime().ToString('o');$summary.process=@{pid=$p.Id;startUtc=$processStart};$summary.executed=$true;$summary.status='Running'
	$null=Wait 'owned listener' {$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);$listeners.Count -eq 1 -and $listeners[0].OwningProcess -eq $p.Id}
	$null=Wait 'project imports' {$s=(Tool 'project.state').data;if($s.activeScenePath -and !$s.assetImportsActive){$s}}
	foreach($asset in Get-ChildItem -LiteralPath (Join-Path $project 'Assets') -File|Where-Object Extension -in @('.obj','.tmat')){$null=Tool 'asset.import' @{path=('Assets/'+$asset.Name);force=$false}}
	$null=Wait 'ordinary cooked mesh outputs' {$s=(Tool 'project.state').data;if(!$s.assetImportsActive -and @(Get-ChildItem -LiteralPath (Join-Path $project 'Build/Assets') -Filter '*.temf' -File -ErrorAction SilentlyContinue).Count -eq 4){$s}}
	foreach($scene in @('Assets/Scenes/EarlyWater.tescene','Assets/Scenes/EarlyWater-CutoutWitness.tescene')){
		$null=Tool 'scene.open' @{path=$scene};$null=Wait 'opened exact scene' {$s=(Tool 'project.state').data;if(!$s.assetImportsActive -and ([string]$s.activeScenePath).Replace('\','/').EndsWith($scene.Substring(7),[StringComparison]::Ordinal)){$s}}
		$null=Tool 'scene_view.trace.start'
		$intermediate=Read-WaterProbeJson (Join-Path $project 'view-camera-plan.json');$intermediate.canonicalPosition.offsetMetres[0]=0.125
		$null=Tool 'scene_view.camera.set' @{position=$intermediate.canonicalPosition;focus=$plan.focus}
		$camera=(Tool 'scene_view.camera.set' @{position=$plan.canonicalPosition;focus=$plan.focus}).data.state;$pose=[string]$camera.queuedPoseSequence
		$graphics=Wait 'Scene graphics view' {$s=(Tool 'scene_view.graphics.get').data;if([uint64]$s.view.lifetimeGeneration -gt 0){$s}}
		$req=(Tool 'scene_view.graphics.request' @{lifecycle=$graphics.lifecycle;view=$graphics.view;baseRevision=$graphics.revision;values=@(@{id=64;value=4})}).data.receipt
		$applied=Wait 'native MSAA4 setting' {$r=(Tool 'scene_view.graphics.receipt' @{graphicsRequestId=$req.graphicsRequestId}).data.receipt;$s=(Tool 'scene_view.graphics.get').data;if($r.reason -ne 0){throw "TERMINAL: MSAA4 rejected $($r.detail)"};if([uint64]$r.appliedFrameId -gt 0 -and ($s.effective.values|Where-Object id -eq 64).value -eq 4){$r}}
		$capture=Wait 'native Scene dimensions' {$r=Tool 'scene_view.capture' @{freshness='latestCompleted'};$c=$r.data;if($c.backendReadback -and !$c.deterministicFallback -and [uint64]$c.frameId -ge [uint64]$applied.appliedFrameId -and !$c.backendTarget.dedicatedCaptureTarget){$r}}
		$width=[int]$capture.data.backendTarget.sourceWidth;$height=[int]$capture.data.backendTarget.sourceHeight;if($width -lt 100 -or $height -lt 100){throw 'Native Scene extent too small'}
		$state=(Tool 'scene_view.state').data.state
		# Compare canonical coordinates at their numeric precision. JSON permits
		# an integer spelling in the authored plan and a float in the receipt.
		$position = $state.camera.position
		$expected = $plan.canonicalPosition
		for ($axis = 0; $axis -lt 3; ++$axis) {
			$cellAxis = @('x', 'y', 'z')[$axis]
			if ([string]$position.cell[$cellAxis] -cne [string]$expected.cell[$cellAxis] -or
				[Math]::Abs([double]$position.offsetMetres[$axis] - [double]$expected.offsetMetres[$axis]) -gt 1e-8) {
				throw 'Final camera position not retained'
			}
		}
		$sceneName=[IO.Path]::GetFileNameWithoutExtension($scene);if($capture.images.Count -eq 1){[IO.File]::WriteAllBytes((Join-Path $work ($sceneName+'.png')),[Convert]::FromBase64String($capture.images[0].data))}
		foreach($case in @($cases|Where-Object scene -ceq $scene)){
			$pixel=Get-WaterCommissionProjection $state $case.worldPoint $width $height;if(!$pixel){throw "Mark $($case.id) outside native viewport"}
			$before=(Tool 'scene_view.state').data.state
			# Numeric readback may choose a rendered frame which the UI never sampled.
			# Retry only with a genuinely newer native pick; every accepted attempt
			# still needs the exact same-frame/pose/AA/extent UI join.
			$attempts=@();$priorFrame=[uint64]0;$join=$null
			$caseDeadline=[datetime]::UtcNow.AddSeconds($TimeoutSeconds)
			for($attempt=1;$attempt -le 4 -and [datetime]::UtcNow -lt $caseDeadline;++$attempt){
				$null=Wait "admitted numeric request $($case.id) attempt $attempt" {$a=(Tool 'renderer.virtualGeometry.authoritativePick' @{viewType='Scene';pixel=$pixel;request=$true;capture=$false}).data.authoritative;if($a.status -ceq 'Pending' -or ($a.status -ceq 'Ready' -and [uint64]$a.pick.frameId -gt $priorFrame -and [uint64]$a.pick.frameId -ge [uint64]$applied.appliedFrameId)){$a}}
				$pick=Wait "fence-proven fresh pick $($case.id) attempt $attempt" {$a=(Tool 'renderer.virtualGeometry.authoritativePick' @{viewType='Scene';pixel=$pixel;request=$false;capture=$false}).data.authoritative;if($a.status -ceq 'Ready' -and [uint64]$a.pick.frameId -gt $priorFrame -and [uint64]$a.pick.frameId -ge [uint64]$applied.appliedFrameId){$a.pick}}
				$null=Assert-WaterPickEnvelope $pick $case
				$priorFrame=[uint64]$pick.frameId
				$coverage=$null
				do{
					$trace=(Tool 'scene_view.trace.get' @{limit=1024}).data.trace
					Write-WaterProbeJson (Join-Path $work ($case.id+'-trace.json')) $trace
					$join=Find-WaterPickPoseJoin $trace $pick $pose $width $height
					$coverage=Get-WaterPickTraceCoverage $trace $pick $pose $width $height
					Write-WaterProbeJson (Join-Path $work ($case.id+'-attempt-current.json')) @{attempt=$attempt;pick=$pick;coverage=$coverage;joined=[bool]$join}
					if($join -or [uint64]$coverage.latestQualifiedFrame -gt [uint64]$pick.frameId){break}
					if($p.HasExited){throw "Owned editor exited during exact join $($case.id)"}
					Start-Sleep -Milliseconds 25
				}while([datetime]::UtcNow -lt $caseDeadline)
				$attempts+=@{attempt=$attempt;pick=$pick;coverage=$coverage;joined=[bool]$join}
				Write-WaterProbeJson (Join-Path $work ($case.id+'-attempts.json')) $attempts
				if($join){break}
			}
			if(!$join){throw "Exact native pick/UI pose join unavailable for $($case.id) after $($attempts.Count) fresh attempts; see $($case.id)-attempts.json"}

			$after=(Tool 'scene_view.state').data.state
			if(($before.camera|ConvertTo-Json -Depth 20 -Compress) -cne ($after.camera|ConvertTo-Json -Depth 20 -Compress) -or $before.projection -cne $after.projection){throw 'Camera input changed around native pixel readback'}
			$summary.results+=@{id=$case.id;scene=$scene;pixel=$pixel;extent=@($width,$height);worldTarget=$case.worldPoint;expectedId=$case.expectedId;expectedKind=$case.expectedKind;pick=$pick;poseSequence=$pose;exactNativeFramePoseJoin=$join;correlationAttempts=$attempts;aaReceipt=$applied;scope='NativeNumericIdentityReadbackOnly';status='ObservedExpectedWinner'}
			Write-WaterProbeJson (Join-Path $work 'summary.json') $summary
		}
		$null=Tool 'scene_view.trace.stop'
	}
	$summary.status='NumericWinnerSmokePassed'
}catch{$summary.status='FailedOrUnavailable';$summary.failure=$_.Exception.Message;throw}
finally{
	if($p -and !$p.HasExited){$null=$p.CloseMainWindow();if(!$p.WaitForExit(6000)){$p.Kill($true);$p.WaitForExit()}}
	Write-WaterProbeJson (Join-Path $work 'summary.json') $summary
}
if($VulkanValidation -and (Select-String -LiteralPath $stdout,$stderr -Pattern 'Validation Error|VUID-' -Quiet)){
	$summary.status='FailedOrUnavailable';$summary.failure='Native Vulkan validation error retained in editor logs';Write-WaterProbeJson (Join-Path $work 'summary.json') $summary;throw $summary.failure
}
if ($env:TERRAENGINE_WATER_EDGE_PIXELS) {
	$trace = @(Get-Content -LiteralPath $stderr | Where-Object {
		$_.StartsWith('WATER_NATIVE {', [StringComparison]::Ordinal) -and $_.EndsWith('}')
	} | ForEach-Object { ConvertFrom-Json -InputObject $_.Substring(13) -AsHashtable })
	$mixed = @()
	$optical = @()
	foreach ($edge in $trace | Where-Object kind -ceq 'water-samples-completed') {
		$cover = @($trace | Where-Object {
			$_.kind -ceq 'water-completed' -and $_.frame -eq $edge.frame -and
			$_.renderer -eq $edge.renderer -and $_.backend -eq $edge.backend -and $_.view -eq $edge.view -and
			$_.sourceTarget -eq $edge.sourceTarget -and $_.waterTarget -eq $edge.waterTarget -and
			$_.waterRevision -eq $edge.waterRevision -and $_.waterEpoch -eq $edge.waterEpoch -and $_.waterTick -eq $edge.waterTick -and
			$_.useEpoch -eq $edge.useEpoch -and $_.samples -eq 4
		})
		if ($cover.Count -ne 1) { continue }
		foreach ($pixel in $edge.pixels) {
			$samples = $pixel.physicalSamples
			$resolve = Measure-WaterMsaaResolve $pixel $edge.colorFormat $edge.depthFormat
			if (($pixel.resolved -join ',') -cne ($samples[0] -join ',')) {
				throw "Final native resolve differs from sample zero on frame $($edge.frame)."
			}
			$water = @($samples | Where-Object { $_[1] -ge 0x80000000L -and $_[3] -eq 0x57415452L })
			$opaque = @($samples | Where-Object { $_[1] -gt 0 -and $_[1] -lt 0x80000000L })
			if ($water.Count -and $opaque.Count) {
				$mixed += @{ acceptedFrame = $edge.frame; target = $edge.waterTarget; useEpoch = $edge.useEpoch; identity = $pixel }
				if ($resolve.colorHasContrast -and $resolve.depthHasContrast) {
					$optical += @{ acceptedFrame = $edge.frame; target = $edge.waterTarget; useEpoch = $edge.useEpoch;
						colorFormat = $edge.colorFormat; depthFormat = $edge.depthFormat; samples = $pixel; resolve = $resolve }
				}
			}
		}
	}
	if ($mixed.Count) {
		$summary.edgeSampleZero = @{status = 'ObservedMixedWaterAndMeshSampleZero'; mixedPixels = $mixed}
	}
	if ($optical.Count) {
		$summary.edgeColorDepth = @{status = 'ObservedMixedWaterAndMeshColorDepthResolve'; mixedPixels = $optical}
	}
	Write-WaterProbeJson (Join-Path $work 'summary.json') $summary
}
Write-Output "Numeric native picking evidence: $work ($($summary.edgeSampleZero.status))"
