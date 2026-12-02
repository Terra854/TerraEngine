#requires -Version 7.4
# Original Coast pilot. Import, planning and evidence inspection launch nothing.
# Only explicit Invoke owns an installed normal editor; no wave APIs are guessed.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function Coast-Require($Value,[string]$Reason){if(!$Value){throw $Reason}}
function Initialize-CoastTools([string]$Root){
	$Root=(Resolve-Path -LiteralPath $Root).Path
	$script:CoastFiles=Import-Module (Join-Path $Root 'WaterProbeFiles.psm1') -PassThru
	$script:CoastPool=Import-Module (Join-Path $Root 'WaterPoolReplay.psm1') -PassThru
	$script:CoastHosts=Import-Module (Join-Path $Root 'WaterProbeHosts.psm1') -PassThru
	$script:CoastCommission=Import-Module (Join-Path $Root 'WaterCommissioningSupport.psm1') -PassThru
}
function Coast-Read($Path){return & $script:CoastFiles {param($p) Read-WaterProbeJson $p} $Path}
function Coast-Write($Path,$Value){& $script:CoastFiles {param($p,$v) Write-WaterProbeJson $p $v} $Path $Value}
function Coast-Artifact($Root,$Relative){return & $script:CoastFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $Root $Relative}
function Coast-Subset($Expected,$Actual){return & $script:CoastPool {param($e,$a) Test-WaterPoolAuthoredSubset $e $a} $Expected $Actual}
function Coast-Rpc($Session,$Operation,$Arguments=@{}){return & $script:CoastPool {param($s,$o,$a) Invoke-WaterPoolTool $s.port $o $a $s.rpcLog} $Session $Operation $Arguments}
function Coast-Wait($Owner,$Stage,$Check,[int]$Seconds=60){
	# Keep caller-bound Scene/session inputs in this module's invocation scope;
	# no helper-module parameter may shadow the caller's session variable.
	$clock=[Diagnostics.Stopwatch]::StartNew();$last=''
	do{if($Owner.process.HasExited){throw ('Owned Coast editor exited: '+$Stage)};try{$answer=& $Check;if($answer){return $answer}}catch{$last=$_.Exception.Message};Start-Sleep -Milliseconds 150}while($clock.Elapsed.TotalSeconds -lt $Seconds)
	throw ('Coast timeout '+$Stage+': '+$last)
}
function Get-WaterCoastAuthoredPose($Scene){
	$cameras=@($Scene.objects|Where-Object {$_.components.Contains('CameraComponent')});Coast-Require ($cameras.Count -eq 1) 'Coast pilot requires one actual authored camera'
	$world=$cameras[0].components.Transform.WorldPose;$q=$world.rotation
	Coast-Require ($q.Count -eq 4 -and [math]::Abs(($q|ForEach-Object {[double]$_*[double]$_}|Measure-Object -Sum).Sum-1) -lt 1e-10) 'Authored camera quaternion must be unit length'
	$w=[double]$q[0];$x=[double]$q[1];$y=[double]$q[2];$z=[double]$q[3]
	# Camera forward is local -Z rotated by the actual authored quaternion.
	$direction=@((-2*($x*$z+$w*$y)),(-2*($y*$z-$w*$x)),(-1+2*($x*$x+$y*$y)))
	$focus=@{cell=@{};offsetMetres=@()};$position=$world.position
	for($axis=0;$axis -lt 3;$axis++){
		$key=@('x','y','z')[$axis];$offset=[double]$position.offsetMetres[$axis]+50*$direction[$axis]
		Coast-Require ([double]::IsFinite($offset)) 'Nonfinite canonical focus'
		$carry=[long][math]::Floor(($offset+32768)/65536)
		$focus.cell[$key]=([Numerics.BigInteger]::Parse([string]$position.cell[$key])+$carry).ToString([Globalization.CultureInfo]::InvariantCulture)
		$focus.offsetMetres+=,($offset-65536*$carry)
	}
	return @{id='authored-camera';cameraObjectId=$cameras[0].uuid;position=$position;focus=$focus;authority='Derived input from pinned source quaternion; rendered consumption requires exact pose trace'}
}
function Test-WaterCoastPins([string]$FixtureRoot){
	$manifest=Coast-Artifact $FixtureRoot 'fixture-manifest.json';$inventory=Coast-Artifact $FixtureRoot 'source-files.json'
	Coast-Require ($manifest.sha256 -ceq '306303db5e08ee11dcf0fd78c18b8d5783070ce6a7f47c935b39d6c1dc8a2359' -and $inventory.sha256 -ceq '451be5fffe4e6140351c67ee6240dcc238256e97041d837d7a936e83be15b7d4') 'Original promoted Coast revision changed; review new pins'
	$pins=Coast-Read (Join-Path $FixtureRoot 'source-files.json')
	foreach($pin in $pins.files){$a=Coast-Artifact $FixtureRoot $pin.path;Coast-Require ($null -ne $a -and $a.sha256 -ceq $pin.sha256 -and $a.bytes -ceq [string]$pin.bytes) ('Coast source differs '+$pin.path)}
	$actual=@();foreach($file in Get-ChildItem (Join-Path $FixtureRoot 'project') -Recurse -Force){Coast-Require (!$file.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Reparse project input';if(!$file.PSIsContainer){$actual+=,[IO.Path]::GetRelativePath($FixtureRoot,$file.FullName).Replace('\','/')}}
	$expected=@($pins.files|Where-Object {$_.path.StartsWith('project/',[StringComparison]::Ordinal)}|ForEach-Object path)
	Coast-Require (!@(Compare-Object ($actual|Sort-Object) ($expected|Sort-Object) -CaseSensitive).Count) 'Unpinned Coast project file'
	return @{manifest=$manifest;inventory=$inventory}
}
function New-WaterCoastRunPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot)
	Initialize-CoastTools $WaterToolRoot
	$install=(Resolve-Path -LiteralPath $InstallRoot).Path;$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
	foreach($p in @($install,$fixture,$root)){& $script:CoastFiles {param($v) Assert-WaterProbeNoReparseAncestor $v} $p}
	Coast-Require (!(Test-Path -LiteralPath $root)) 'Coast pilot output must be fresh'
	foreach($source in @($install,$fixture)){$prefix=$source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;$owned=$root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;Coast-Require ($root -ine $source -and !$root.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and !$source.StartsWith($owned,[StringComparison]::OrdinalIgnoreCase)) 'Coast source/install/output must be disjoint'}
	$pins=Test-WaterCoastPins $fixture;$manifest=Coast-Read (Join-Path $fixture 'fixture-manifest.json')
	$scenes=@();foreach($id in @('lake-island','river-curved','ocean-horizon-exclusion')){
		$f=@($manifest.fixtures|Where-Object id -CEQ $id);Coast-Require ($f.Count -eq 1) 'Missing/ambiguous actual Coast scene';$f=$f[0]
		$source=Coast-Read (Join-Path $fixture $f.scene);$bodies=@($source.objects|Where-Object {$_.components.Contains('WaterBodyComponent')})
		Coast-Require (@($bodies|Where-Object uuid -CEQ $f.bodyId).Count -eq 1) 'Primary authored body missing'
		$scenes+=,@{id=$id;sourceScene=$f.scene;scene=$f.scene.Substring('project/'.Length);bodyId=$f.bodyId;source=Coast-Artifact $fixture $f.scene;pose=Get-WaterCoastAuthoredPose $source;bodies=@($bodies|ForEach-Object {@{objectId=$_.uuid;properties=$_.components.WaterBodyComponent}})}
	}
	$installed=@();foreach($p in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll','Editor/Shaders/Water/WaterSurface.mesh.spv','Editor/Shaders/Water/WaterSurface.frag.spv')){$a=Coast-Artifact $install $p;Coast-Require ($null -ne $a) ('Missing installed prerequisite '+$p);$installed+=,$a}
	$null=[IO.Directory]::CreateDirectory($root);Copy-Item -LiteralPath (Join-Path $fixture 'project') -Destination (Join-Path $root 'project') -Recurse
	$plan=@{schemaVersion=1;fixtureId='water-coast-native-pilot-v1';grade='Unverified';runNonce=[guid]::NewGuid().ToString('N');adapterUuid=$AdapterUuid;install=$install;fixture=$fixture;fixturePins=$pins;installed=$installed;root=$root;project=(Join-Path $root 'project');scenes=$scenes;nativeAPIs='No managed Water query/wave API assumed; source recipes do not establish native support'}
	Coast-Write (Join-Path $root 'coast-plan.json') $plan;return $plan
}
function Get-WaterCoastNativeEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Trace,[Parameter(Mandatory)]$Capture,[Parameter(Mandatory)]$PoseJoin,[Parameter(Mandatory)][string]$PoseSequence,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[int]$ValidationErrorCount=-1)
	$r=@{grade='Unverified';sampledImage='Unverified';waterWork='Unverified';unoverlaid='Unverified';pointWetDry='Unverified';perBodySelection='Unverified';horizon='Unverified';waveParity='Unverified';missing=@()}
	try{
		$devices=@($Trace|Where-Object kind -CEQ 'adapter-selected')
		Coast-Require ($devices.Count -eq 1 -and $devices[0].schemaVersion -eq 1 -and $devices[0].deviceUuid -ceq $AdapterUuid -and $devices[0].validationEnabled -is [bool] -and $devices[0].validationEnabled -and $ValidationErrorCount -eq 0) 'Selected device/validation proof unavailable or failed'
		$c=$Capture;$p=$PoseJoin;$owner=$p.content
		Coast-Require ($c.backendReadback -is [bool] -and $c.backendReadback -and $c.deterministicFallback -is [bool] -and !$c.deterministicFallback -and !$c.backendTarget.dedicatedCaptureTarget -and $c.sourceKind -ceq 'scene_view' -and $c.imageStage -ceq 'composited') 'Not ordinary composited native Scene capture'
		Coast-Require ($p.uiCompletionObserved -is [bool] -and $p.uiCompletionObserved -and [uint64]$p.uiSubmissionSerial -gt 0 -and [uint64]$p.observedCompletedUiSubmissionSerial -ge [uint64]$p.uiSubmissionSerial) 'No completed actual Scene sampling'
		Coast-Require ([string]$owner.frameId -ceq [string]$c.frameId -and [string]$owner.poseSequence -ceq $PoseSequence -and [string]$owner.settingsRevision -ceq [string]$c.settingsRevision -and [string]$owner.rendererSessionGeneration -ceq [string]$c.backendTarget.rendererSessionGeneration -and [string]$owner.targetGeneration -ceq [string]$c.backendTarget.targetGeneration -and $owner.outputKind -eq 1 -and $owner.viewType -eq 1 -and $owner.aaMode -eq 0 -and $owner.outputWidth -eq $c.width -and $owner.outputHeight -eq $c.height) 'Exact image/pose/lifetime differs'
		$r.sampledImage='ObservedExactCompletedScenePoseImage'
		if($c.Contains('overlaysIncluded') -and $c.overlaysIncluded -is [bool] -and !$c.overlaysIncluded){$r.unoverlaid='ObservedProducerReportsNoOverlays'}else{$r.missing+='Producer did not prove unoverlaid output'}
		$views=@($Trace|Where-Object {$_.kind -ceq 'view-admitted' -and [string]$_.frame -ceq [string]$c.frameId -and [string]$_.renderer -ceq [string]$owner.rendererSessionGeneration -and [string]$_.backend -ceq [string]$owner.backendResourceGeneration -and [string]$_.sourceTarget -ceq [string]$owner.targetGeneration -and [string]$_.settingsRevision -ceq [string]$owner.settingsRevision -and $_.outputKind -eq 1})
		Coast-Require ($views.Count -eq 1) 'Missing/ambiguous exact native Scene admission';$v=$views[0]
		Coast-Require ($v.aaMode -eq 0 -and $v.upscalingMode -eq 0 -and $v.samples -eq 1 -and $v.temporalResolveCount -eq 0 -and $v.opaqueRateAttachment -is [bool] -and !$v.opaqueRateAttachment -and $v.waterDemand -is [bool] -and $v.waterDemand -and $v.waterRecorded -is [bool] -and $v.waterRecorded -and $v.waterTriangles -gt 0 -and [uint64]$v.waterTarget -gt 0 -and [string]$v.waterTarget -ceq [string]$owner.postProcessTargetGeneration -and $v.internalWidth -eq $owner.internalWidth -and $v.internalHeight -eq $owner.internalHeight) 'Native Water work/settings/target unavailable'
		$fences=@($Trace|Where-Object {$f=$_;if($f.kind -cne 'water-completed'){return $false};$equal=$true;foreach($k in @('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick')){if(!$f.Contains($k) -or [string]$f[$k] -cne [string]$v[$k]){$equal=$false}};$equal -and $f.samples -eq $v.samples -and $f.triangles -eq $v.waterTriangles -and [uint64]$f.useEpoch -gt 0 -and [uint64]$f.observedEpoch -ge [uint64]$f.useEpoch})
		Coast-Require ($fences.Count -eq 1) 'Exact completed typed Water target use unavailable'
		$r.admission=$v;$r.completion=$fences[0];$r.waterWork='ObservedExactCapturedViewWaterAdmissionAndFence';$r.grade='ObservedNativeCoastViewSupport'
		$r.missing+='Per-point wet/dry, exact selected body, infinite horizon/clip/rebase and visible wave/query parity need independent actual probes'
	}catch{$r.missing+=,$_.Exception.Message};return $r
}
function Test-CoastEffectiveAAOff($Snapshot){
	if($null -eq $Snapshot -or !$Snapshot.Contains('effective') -or $null -eq $Snapshot.effective -or !$Snapshot.effective.Contains('values')){return $false}
	$fields=@($Snapshot.effective.values|Where-Object id -EQ 64)
	if($fields.Count -ne 1){return $false};$v=$fields[0].value
	return $v -isnot [bool] -and $v -isnot [string] -and $v -in @(0) -and $v -is [ValueType]
}
function Get-CoastAAEvidence($Before,$Current,$Receipt=$null,[string]$RequestId=''){
	$r=@{grade='Unverified';requestSubmitted=($null -ne $Receipt);receipt=$Receipt;before=$Before;effective=$Current;minimumFrame='0';reason='Effective AAOff or exact terminal receipt not observed'}
	try{
		Coast-Require ((Coast-Subset $Before.lifecycle $Current.lifecycle) -and (Coast-Subset $Current.lifecycle $Before.lifecycle) -and (Coast-Subset $Before.view $Current.view) -and (Coast-Subset $Current.view $Before.view)) 'Scene graphics physical owner changed'
		Coast-Require (Test-CoastEffectiveAAOff $Current) 'Actual effective Scene AA is not Off'
		Coast-Require ([uint64]$Current.effective.publishedFrameId -gt 0 -and [uint64]$Current.effective.revision -gt 0) 'No actual published effective Scene snapshot'
		if($null -eq $Receipt){
			Coast-Require ((Test-CoastEffectiveAAOff $Before) -and !$RequestId) 'No-request path must observe existing Off, not invent an application'
			$r.grade='ObservedAlreadyEffectiveAAOff';$r.reason='Already effective; no graphics request submitted';$r.minimumFrame=[string]$Current.effective.publishedFrameId;return $r
		}
		Coast-Require ($RequestId -cmatch '^[1-9][0-9]*$' -and [string]$Receipt.graphicsRequestId -ceq $RequestId) 'Graphics receipt request identity differs'
		Coast-Require ($Receipt.reason -eq 0) ('Graphics request failed: '+$Receipt.detail)
		# Production enum has no Unchanged state: 0/1/2 are pending and 5 is Applied.
		# A pending receipt is never relabelled Applied merely because old state is Off.
		if($Receipt.state -in @(0,1,2)){$r.reason='Actual request remains pending state '+[string]$Receipt.state;return $r}
		Coast-Require ($Receipt.state -eq 5 -and [uint64]$Receipt.appliedFrameId -gt 0 -and [uint64]$Receipt.effectiveRevision -gt 0) 'No actual Applied terminal receipt'
		# Scene local owner revision differs from the merged effective snapshot's
		# revision; preserve both namespaces and compare the receipt to its owner.
		Coast-Require ([string]$Current.revision -ceq [string]$Receipt.effectiveRevision -and [uint64]$Current.effective.publishedFrameId -ge [uint64]$Receipt.appliedFrameId) 'Applied Scene owner not reflected by current effective publication'
		$r.grade='ObservedAppliedAAOff';$r.minimumFrame=[string]$Current.effective.publishedFrameId;$r.reason='Actual same-ID Applied receipt and effective Off snapshot observed'
	}catch{$r.reason=$_.Exception.Message};return $r
}
function Invoke-WaterCoastReplay {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][string]$WaterToolRoot,[ValidateRange(1024,65535)][int]$Port=43248,[ValidateSet('lake-island','river-curved','ocean-horizon-exclusion')][string[]]$SceneId=@())
	Initialize-CoastTools $WaterToolRoot
	& $script:CoastPool {param($p) Assert-WaterPoolNativeOptIn;Assert-WaterPoolInstalledPins $p} $Plan
	if($Plan.fixtureId -ceq 'water-coast-wave-native-pilot-v1'){$null=Test-WaterCoastWavePins $Plan.fixture}else{$null=Test-WaterCoastPins $Plan.fixture}
	$selected=@($Plan.scenes);if($SceneId.Count){Coast-Require ($SceneId.Count -eq @($SceneId|Sort-Object -Unique).Count) 'Duplicate Coast scene selection';$selected=@($Plan.scenes|Where-Object {$_.id -cin $SceneId});Coast-Require ($selected.Count -eq $SceneId.Count) 'Selected scene absent from frozen plan'}	Coast-Require (!(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)) 'Coast replay requires free owned MCP port'
	$root=Join-Path $Plan.root 'Editor';Coast-Require (!(Test-Path $root)) 'Use fresh Coast editor evidence directory';$null=[IO.Directory]::CreateDirectory($root)
	$prefs=Join-Path $root 'preferences.json';Coast-Write $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true}
	$template=Join-Path $Plan.install 'Editor/Project/Templates/UserSettings';$settings=Join-Path $Plan.project 'UserSettings';if((Test-Path $template)-and !(Test-Path $settings)){Copy-Item -LiteralPath $template -Destination $settings -Recurse}
	$envs=& $script:CoastPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $root;$envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
	foreach($key in @('TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID')){$envs[$key]=''}
	$startupOverride=$null
	if($SceneId.Count -eq 1){
		# Change only the disposable project's real bootstrap input, never the
		# pinned fixture source, so River/Ocean do not intentionally boot Lake.
		$gamePath=Join-Path $Plan.project 'game.json';$game=Coast-Read $gamePath;$before=$game.startupScene;$game.startupScene=$selected[0].scene.Replace('Assets/','');Coast-Write $gamePath $game
		$startupOverride=@{requestedScene=$selected[0].id;before=$before;after=$game.startupScene;authoredProjectGameSha256=(Get-FileHash $gamePath -Algorithm SHA256).Hash.ToLowerInvariant();scope='Real disposable startup input, not proof of native first-scene consumption'}
	}
	$owner=$null;$report=@{schemaVersion=1;fixtureId=$Plan.fixtureId;grade='Unverified';runNonce=$Plan.runNonce;scenes=@();missing=@('No native managed wave/query parity or horizon acceptance assumed')}
	$report.selectedSceneIds=@($selected.id);$report.startupOverride=$startupOverride;if($Plan.Contains('startupSceneOverride')){$report.preparedStartupOverride=$Plan.startupSceneOverride}
	try{
		$owner=& $script:CoastHosts {param($p,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $r $e} $Plan $root $envs
		$s=@{owner=$owner;port=$Port;root=$root;rpcLog=(Join-Path $root 'rpc.jsonl')}
		$report.initialProjectState=Coast-Wait $owner 'owned listener' {$listeners=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue);if($listeners.Count -ne 1 -or $listeners[0].OwningProcess -ne $owner.process.Id){return};$v=(Coast-Rpc $s 'project.state').data;if($v.projectRoot -ieq $Plan.project -and !$v.assetImportsActive){$v}}
		$assets=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat')
		foreach($asset in $assets){$null=Coast-Rpc $s 'asset.import' @{path='Assets/'+$asset.Name;force=$false}}
		$report.depthImports=@()
		if($Plan.fixtureId -ceq 'water-coast-wave-native-pilot-v1'){
			foreach($relative in $Plan.depthAssetSources){$entry=@{source=$relative;grade='Unverified';receipt=$null;missing=@()};$report.depthImports+=,$entry;try{$entry.receipt=(Coast-Rpc $s 'asset.import' @{path=$relative;force=$false}).data}catch{$entry.missing+=,$_.Exception.Message}}
		}
		$expectedMeshes=@($assets|Where-Object Extension -CEQ '.obj').Count
		$null=Coast-Wait $owner 'actual import settlement' {$v=(Coast-Rpc $s 'project.state').data;$c=@(Get-ChildItem (Join-Path $Plan.project 'Build/Assets') -Filter '*.temf' -File -ErrorAction SilentlyContinue);if(!$v.assetImportsActive -and $c.Count -eq $expectedMeshes){$v}}
		if($Plan.fixtureId -ceq 'water-coast-wave-native-pilot-v1'){
			foreach($entry in $report.depthImports){$entry.evidence=Get-WaterCoastDepthImportEvidence -Project $Plan.project -SourceRelative $entry.source -ImportReceipt $entry.receipt;$entry.grade=$entry.evidence.grade}
		}
		foreach($scene in $selected){
			$row=@{id=$scene.id;scene=$scene.scene;grade='Unverified';codec=@();capture=$null;native=$null;missing=@()};$report.scenes+=,$row;$traceStarted=$false
			try{
				$null=Coast-Rpc $s 'scene.open' @{path=$scene.scene}
				$null=Coast-Wait $owner 'actual opened Coast scene' {$v=(Coast-Rpc $s 'project.state').data;if(!$v.assetImportsActive -and ([string]$v.activeScenePath).Replace('\','/').EndsWith($scene.scene.Replace('Assets/',''),[StringComparison]::Ordinal)){$v}}
				foreach($body in $scene.bodies){$v=(Coast-Rpc $s 'component.get' @{object=$body.objectId;component='WaterBodyComponent'}).data;Coast-Require (Coast-Subset $body.properties $v.properties) 'Actual Coast component differs';$row.codec+=,@{objectId=$body.objectId;grade='ObservedActualAuthoredPayload';properties=$v.properties}}
				$g=(Coast-Rpc $s 'scene_view.graphics.get').data;$row.graphicsBefore=$g;$row.graphicsReceipt=$null;$row.graphicsRequestSubmitted=$false
				if(Test-CoastEffectiveAAOff $g){
					$control=Coast-Wait $owner 'observed existing Scene AA Off' {
						$current=(Coast-Rpc $s 'scene_view.graphics.get').data;$status=Get-CoastAAEvidence $g $current
						$row.graphicsControl=$status;if($status.grade -ceq 'ObservedAlreadyEffectiveAAOff'){$status}
					}
				}else{
					$req=(Coast-Rpc $s 'scene_view.graphics.request' @{lifecycle=$g.lifecycle;view=$g.view;baseRevision=$g.revision;values=@(@{id=64;value=0})}).data.receipt
					$row.graphicsRequestSubmitted=$true;$row.graphicsReceipt=$req
					$control=Coast-Wait $owner 'actual applied Scene AA Off' {
						$v=(Coast-Rpc $s 'scene_view.graphics.receipt' @{graphicsRequestId=$req.graphicsRequestId}).data.receipt;$current=(Coast-Rpc $s 'scene_view.graphics.get').data
						$row.graphicsReceipt=$v;$status=Get-CoastAAEvidence $g $current $v ([string]$req.graphicsRequestId);$row.graphicsControl=$status
						if($v.reason -ne 0 -or $v.state -in @(3,4,6,7)){throw $status.reason};if($status.grade -ceq 'ObservedAppliedAAOff'){$status}
					}
				}
				$row.graphicsEffective=$control.effective;$minimumFrame=[uint64]$control.minimumFrame
				$row.visualization=(Coast-Rpc $s 'scene_view.visualization.set' @{mode='off'}).data
				Coast-Require ($row.visualization.state.visualization -cin @('Off','off','none')) 'Actual Scene visualization did not report Off';$null=Coast-Rpc $s 'scene_view.trace.start';$traceStarted=$true
				$camera=(Coast-Rpc $s 'scene_view.camera.set' @{position=$scene.pose.position;focus=$scene.pose.focus}).data.state;$row.queuedPoseSequence=[string]$camera.queuedPoseSequence;$row.cameraState=$camera;if($scene.Contains('waveQueryCommissioning')){$row.waveQueryCommissioning='Unverified';$row.depthCommissioning='Unverified';$row.cameraReference=$scene.pose.reference;$row.projectionReference='Unverified: current Scene camera API sets canonical endpoints only, not authored FOV/far plane'}
				# A submitted image may precede its UI fence by several frames. Keep
				# that exact pose/view/target candidate while its own fence drains;
				# repeatedly replacing it with latestCompleted can chase the fence
				# forever. A reference cell survives the wait callback's local scope.
				$pendingSceneCapture=@{value=$null}
				$row.captureWait=@{nativeCaptureAttempts=0;tracePolls=0;heldExactFrameId=$null;completed=$false;lastObservedCompletedUiSerial=$null}
				$cap=Coast-Wait $owner 'exact normal Scene image' {
					$v=$pendingSceneCapture.value
					if($null -eq $v){
						$row.captureWait.nativeCaptureAttempts++
						$v=Coast-Rpc $s 'scene_view.capture' @{freshness='latestCompleted';imageStage='composited';includeOverlays=$false};$c=$v.data
						if(!$c.backendReadback -or $c.deterministicFallback -or !$c.backendTarget -or $c.backendTarget.dedicatedCaptureTarget -or $v.images.Count -ne 1 -or [uint64]$c.frameId -lt [uint64]$minimumFrame){return}
					}else{$c=$v.data}
					$row.captureWait.tracePolls++
					$t=(Coast-Rpc $s 'scene_view.trace.get' @{afterSequence='0';limit=1024}).data.trace
					$join=& $script:CoastCommission {param($t,$c,$seq) Find-WaterCommissionPoseJoin $t $c $seq} $t $c $row.queuedPoseSequence
					# Freeze only after an actual accepted UI sample establishes the
					# expected pose and exact capture tuple; an older pose cannot stall
					# admission of the queued camera state. Completion stays independent.
					if(!$join){return};$pendingSceneCapture.value=$v;$row.captureWait.heldExactFrameId=[string]$c.frameId;$row.captureWait.lastObservedCompletedUiSerial=[string]$join.observedCompletedUiSubmissionSerial
					if(!$join.uiCompletionObserved){return};$row.captureWait.completed=$true;$v.poseJoin=$join;$v.trace=$t;return $v
				} 25
				$path=$scene.id+'.png';[IO.File]::WriteAllBytes((Join-Path $root $path),[Convert]::FromBase64String($cap.images[0].data));$row.capture=$cap.data;$row.artifact=Coast-Artifact $root $path;$row.poseJoin=$cap.poseJoin;Coast-Write (Join-Path $root ($scene.id+'-trace.json')) $cap.trace
				# Frame-bounded native matching avoids sample-times-entire-growing-log joins.
				$row.native=Coast-Wait $owner 'exact Water fence drain' {
					$native=& $script:CoastPool {param($p) Read-WaterPoolTrace $p} (Join-Path $root 'stderr.log')
					$r=Get-WaterCoastNativeEvidence -Trace $native -Capture $cap.data -PoseJoin $cap.poseJoin -PoseSequence $row.queuedPoseSequence -AdapterUuid $Plan.adapterUuid -ValidationErrorCount $(if(Select-String -LiteralPath (Join-Path $root 'stderr.log') -SimpleMatch 'VUID-' -Quiet){1}else{0})
					if($r.grade -ceq 'ObservedNativeCoastViewSupport'){$r}
				} 15
				$row.grade='ObservedNativeCoastViewSupport'
			}catch{$row.missing+=,$_.Exception.Message}finally{if($traceStarted){try{$null=Coast-Rpc $s 'scene_view.trace.stop'}catch{$row.missing+=,'Trace stop failed: '+$_.Exception.Message}}}
		}
	}catch{$report.missing+=,$_.Exception.Message}finally{if($owner){$report.close=& $script:CoastHosts {param($o) Close-WaterHost $o} $owner};$report.executionGrade=if($report.scenes.Count -eq $selected.Count -and !@($report.scenes|Where-Object grade -CNE 'ObservedNativeCoastViewSupport').Count -and $report.Contains('close') -and !$report.close.forced -and $report.close.exitCode -eq 0){if($selected.Count -eq 3){'ObservedThreeNativeCoastViews'}else{'ObservedSelectedNativeCoastViews'}}else{'Unverified'};Coast-Write (Join-Path $Plan.root 'coast-pilot-summary.json') $report}
	return $report
}
Export-ModuleMember -Function New-WaterCoastRunPlan,Invoke-WaterCoastReplay,Get-WaterCoastNativeEvidence,Get-WaterCoastAuthoredPose
# Separate authored-wave fixture family. The original Coast constructor and its
# scene schema remain unchanged; this parser uses scene-manifest.json explicitly.
function Test-WaterCoastWavePins([string]$FixtureRoot){
	$manifest=Coast-Artifact $FixtureRoot 'scene-manifest.json';$inventory=Coast-Artifact $FixtureRoot 'source-files.json'
	Coast-Require ($null -ne $manifest -and $null -ne $inventory -and $manifest.sha256 -ceq 'bd09000abfc32972b7d2a9539e078632f2d231adf05abab59b8cf88e57830ca0' -and $inventory.sha256 -ceq 'f11bf1c6b13e6ba55c8d136d6beb8f33f224ff9d6e79b47edfcd611993d8a961') 'Promoted CoastWaveScenes revision changed; review new pins'
	$pins=Coast-Read (Join-Path $FixtureRoot 'source-files.json')
	foreach($pin in $pins.files){$a=Coast-Artifact $FixtureRoot $pin.path;Coast-Require ($null -ne $a -and $a.sha256 -ceq $pin.sha256 -and $a.bytes -ceq [string]$pin.bytes) ('Coast wave source differs '+$pin.path)}
	$actual=@();foreach($file in Get-ChildItem (Join-Path $FixtureRoot 'project') -Recurse -Force){Coast-Require (!$file.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) 'Reparse wave project';if(!$file.PSIsContainer){$actual+=,[IO.Path]::GetRelativePath($FixtureRoot,$file.FullName).Replace('\','/')}}
	$expected=@($pins.files|Where-Object {$_.path.StartsWith('project/',[StringComparison]::Ordinal)}|ForEach-Object path)
	Coast-Require (!@(Compare-Object ($actual|Sort-Object) ($expected|Sort-Object) -CaseSensitive).Count) 'Unpinned/missing Coast wave project source'
	return @{manifest=$manifest;inventory=$inventory}
}
function New-WaterCoastWaveRunPlan {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,[Parameter(Mandatory)][string]$FixtureRoot,[Parameter(Mandatory)][string]$WaterToolRoot,[string[]]$ScenarioId=@('shore-oblique-calm'),[switch]$Disabled)
	Initialize-CoastTools $WaterToolRoot
	$install=(Resolve-Path -LiteralPath $InstallRoot).Path;$fixture=(Resolve-Path -LiteralPath $FixtureRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
	foreach($p in @($install,$fixture,$root)){& $script:CoastFiles {param($v) Assert-WaterProbeNoReparseAncestor $v} $p}
	Coast-Require (!(Test-Path -LiteralPath $root)) 'Wave pilot output must be fresh'
	foreach($source in @($install,$fixture)){$prefix=$source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;$owned=$root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar;Coast-Require ($root -ine $source -and !$root.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and !$source.StartsWith($owned,[StringComparison]::OrdinalIgnoreCase)) 'Wave source/install/output must be disjoint'}
	$pins=Test-WaterCoastWavePins $fixture;$manifest=Coast-Read (Join-Path $fixture 'scene-manifest.json')
	Coast-Require ($manifest.schemaVersion -eq 1 -and $manifest.fixtureId -ceq 'coast-wave-depth-original-v1' -and $ScenarioId.Count -gt 0 -and $ScenarioId.Count -eq @($ScenarioId|Sort-Object -Unique).Count) 'Wave scenario selection invalid'
	$scenes=@();foreach($id in $ScenarioId){
		$entry=@($manifest.scenarios|Where-Object {$_.scenario -ceq $id -and $_.disabled -is [bool] -and $_.disabled -eq [bool]$Disabled});Coast-Require ($entry.Count -eq 1) 'Unknown/ambiguous wave scenario';$entry=$entry[0]
		$relative='project/Assets/'+$entry.scene;$scene=Coast-Read (Join-Path $fixture $relative);$bodies=@($scene.objects|Where-Object {$_.components.Contains('WaterBodyComponent')})
		Coast-Require ($bodies.Count -eq 1 -and $bodies[0].uuid -ceq $entry.bodyId) 'Actual authored wave body differs'
		$scenes+=,@{id=($id+$(if($Disabled){'-disabled'}else{''}));scenario=$id;disabled=[bool]$Disabled;sourceScene=$relative;scene=('Assets/'+$entry.scene);bodyId=$entry.bodyId;source=Coast-Artifact $fixture $relative;pose=@{id=$entry.cameraInput.id;position=$entry.cameraInput.position;focus=$entry.cameraInput.focus;reference=$entry.cameraInput;authority='Exact pinned canonical camera endpoints; projection must be observed separately'};bodies=@(@{objectId=$bodies[0].uuid;properties=$bodies[0].components.WaterBodyComponent});depthAssetId=$entry.depthAssetId;depthModeRequested=$entry.depthModeRequested;waveQueryCommissioning='Unverified';depthCommissioning='Unverified'}
	}
	$installed=@();foreach($p in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll','Editor/Shaders/Water/WaterSurface.mesh.spv','Editor/Shaders/Water/WaterSurface.frag.spv')){$a=Coast-Artifact $install $p;Coast-Require ($null -ne $a) ('Missing installed prerequisite '+$p);$installed+=,$a}
	$null=[IO.Directory]::CreateDirectory($root);$project=Join-Path $root 'project';Copy-Item -LiteralPath (Join-Path $fixture 'project') -Destination $project -Recurse
	$game=Coast-Read (Join-Path $project 'game.json');$before=$game.startupScene;$game.startupScene=$scenes[0].scene.Replace('Assets/','');Coast-Write (Join-Path $project 'game.json') $game
	$plan=@{schemaVersion=1;fixtureId='water-coast-wave-native-pilot-v1';grade='Unverified';runNonce=[guid]::NewGuid().ToString('N');adapterUuid=$AdapterUuid;install=$install;fixture=$fixture;fixturePins=$pins;installed=$installed;root=$root;project=$project;scenes=$scenes;startupSceneOverride=@{before=$before;after=$game.startupScene;scope='Real disposable startup selection; consumption requires initial actual project state'};depthAssetSources=@('Assets/ShoreCrossX.tewaterdepth');nativeAPIs='Ordinary typed depth import/source metadata can be observed; no native retained-field generation or wave/query schema is invented'}
	Coast-Write (Join-Path $root 'coast-wave-plan.json') $plan;return $plan
}
function ConvertTo-CoastAssetRelative([string]$Value,[switch]$AllowProjectPrefix){
	# API import paths are relative to Assets, whereas caller source paths are
	# project-relative. Remove only that declared namespace prefix, never '..'.
	Coast-Require (![string]::IsNullOrWhiteSpace($Value) -and $Value -ceq $Value.Trim() -and !$Value.Contains('\') -and !$Value.Contains(':') -and ![IO.Path]::IsPathRooted($Value)) 'Asset path is not canonical relative vocabulary'
	if($AllowProjectPrefix -and $Value.StartsWith('Assets/',[StringComparison]::Ordinal)){$Value=$Value.Substring(7)}
	Coast-Require (!@($Value.Split('/')|Where-Object {$_ -in @('','.','..')}).Count) 'Asset path contains empty/traversal segments'
	return $Value
}
function Get-CoastRegistryGeneration($Value){
	Coast-Require ($Value -is [string] -or $Value -is [int] -or $Value -is [long] -or $Value -is [uint32] -or $Value -is [uint64] -or $Value -is [Numerics.BigInteger]) 'Registry generation is not an exact uint64 value'
	Coast-Require ([string]$Value -cmatch '^[1-9][0-9]*$') 'Registry generation must be positive canonical integer'
	return [uint64]::Parse([string]$Value,[Globalization.CultureInfo]::InvariantCulture)
}
function Get-WaterCoastDepthImportEvidence {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$Project,[Parameter(Mandatory)][string]$SourceRelative,$ImportReceipt=$null)
	$r=@{grade='Unverified';artifactGrade='Unverified';importReceipt=$ImportReceipt;importDiagnostic='Unverified';registeredGeneration=$null;registryGrade='Unverified';latestImportApplied='Unverified';nativeDepthCommissioning='Unverified';waveQueryCommissioning='Unverified';missing=@()}
	try{
		Coast-Require ($SourceRelative.StartsWith('Assets/',[StringComparison]::Ordinal)) 'Source depth path must use project Assets namespace'
		$assetRelative=ConvertTo-CoastAssetRelative $SourceRelative -AllowProjectPrefix
		$source=Coast-Artifact $Project $SourceRelative;Coast-Require ($null -ne $source) 'Depth source missing';$payload=Coast-Read (Join-Path $Project $SourceRelative)
		Coast-Require ($payload.schemaVersion -eq 1 -and $payload.assetId -ceq 'e5100000000000000000000000000001') 'Typed source depth identity differs'
		$metaArtifact=Coast-Artifact $Project ($SourceRelative+'.meta');Coast-Require ($null -ne $metaArtifact) 'Actual importer metadata unavailable';$meta=Coast-Read (Join-Path $Project $metaArtifact.path)
		Coast-Require ($meta.importerName -is [string] -and $meta.guid -is [string] -and $meta.compiledPath -is [string] -and $meta.importerName -ceq 'WaterShoreDepthImporter' -and $meta.guid -ceq $payload.assetId) 'Actual native importer/type/UUID differs'
		$compiledRelative=ConvertTo-CoastAssetRelative ([string]$meta.compiledPath)
		$compiled=Coast-Artifact (Join-Path $Project 'Build/Assets') $compiledRelative
		Coast-Require ($null -ne $compiled -and $compiled.sha256 -ceq $source.sha256 -and $compiled.bytes -ceq $source.bytes) 'Published typed cooked envelope absent or different'
		# Retain actual raw byte/hash facts even when response vocabulary is the
		# old erroneous mesh-specific branch rather than a typed import response.
		$r.artifactGrade='ObservedTypedMetadataAndMatchingCookedBytes';$r.assetId=$meta.guid;$r.source=$source;$r.metadata=$metaArtifact;$r.cooked=$compiled;$r.cookedRoot='project/Build/Assets';$r.canonicalAssetRelative=$assetRelative;$r.compiledAssetRelative=$compiledRelative
		Coast-Require ($ImportReceipt -is [Collections.IDictionary] -and $ImportReceipt.Contains('path') -and $ImportReceipt.Contains('status') -and $ImportReceipt.path -is [string] -and $ImportReceipt.status -is [string]) 'No actual matching native import request receipt'
		$receiptRelative=ConvertTo-CoastAssetRelative ([string]$ImportReceipt.path) -AllowProjectPrefix
		Coast-Require ($receiptRelative -ceq $assetRelative) 'Actual import receipt names a different asset'
		$r.receiptCanonicalAssetRelative=$receiptRelative
		if($ImportReceipt.status -ceq 'needsRebuild' -and $ImportReceipt.Contains('virtualGeometry') -and $ImportReceipt.virtualGeometry -is [Collections.IDictionary]){
			$r.grade='ObservedCookedDepthWithLegacyMeshDiagnostic';$r.importDiagnostic='LegacyMeshSpecificNeedsRebuildDoesNotDescribeTypedDepth'
			$r.missing+='Actual legacy mesh needsRebuild response retained; it is not a typed depth failure or latest-request application receipt'
		}elseif($ImportReceipt.status -ceq 'queued'){$r.grade='ObservedTypedImporterAndCookedEnvelope';$r.importDiagnostic='ObservedQueuedRequestNotApplied'}
		elseif($ImportReceipt.status -ceq 'imported'){$r.grade='ObservedTypedImporterAndCookedEnvelope';$r.importDiagnostic='LegacyImportedStatusNotLatestApplicationProof'}
		else{throw 'Unsupported actual depth import response status'}
		if($ImportReceipt.Contains('retainedWaterShoreDepth') -and $null -ne $ImportReceipt.retainedWaterShoreDepth){
			$owner=$ImportReceipt.retainedWaterShoreDepth;$r.retainedWaterShoreDepth=$owner
			Coast-Require ($owner -is [Collections.IDictionary] -and $owner.assetId -is [string] -and $owner.path -is [string] -and $owner.assetId -ceq $meta.guid) 'Retained registry UUID differs from typed metadata'
			$path=ConvertTo-CoastAssetRelative ([string]$owner.path)
			Coast-Require ($path -ceq $compiledRelative) 'Retained registry canonical cooked path differs'
			$generation=Get-CoastRegistryGeneration $owner.generation
			$r.registeredGeneration=[string]$generation;$r.registryGrade='ObservedRetainedRegistryOwner';$r.registryScope='Actual retained ResourceManager owner; may predate this queued import'
		}
		$r.missing+='Queued request and retained registry owner do not prove latest import applied, active body depth use, field/sample source or wave/GPU parity'
	}catch{$r.grade='Unverified';$r.missing+=,$_.Exception.Message};return $r
}
Export-ModuleMember -Function New-WaterCoastWaveRunPlan,Get-WaterCoastDepthImportEvidence
