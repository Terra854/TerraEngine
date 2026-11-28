#requires -Version 7.4
<# Normal installed editor OR packaged-runtime sequence collection. Coordinate
GPU ownership before invoking without -PrepareOnly. This never installs binaries.
Optional -ReuseDirectory prepares one exclusively owned disposable project and
one export per host/source/build identity. Repeated invocations use fresh output
roots and independent process boots. Never share a cache with another live host.
-PrepareOnly materializes inputs but never exports or launches any process.
Example: ... -ReuseDirectory C:/Temp/temporal-cache -OutputDirectory C:/Temp/run-02
Collection alone is Unverified for image quality; run the independent strict
scorer only after paired references/native owner proofs are actually available.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$SourceProject,
 [Parameter(Mandatory)][string]$PlanDirectory,[Parameter(Mandatory)][string]$OutputDirectory,
 [int]$McpPort=43229,[int]$TimeoutSeconds=1200,[switch]$PrepareOnly,[string]$ReuseDirectory)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'GameViewTemporalSequenceReuse.psm1') -Force
function Sequence-Require([bool]$Condition,[string]$Message) { if(!$Condition){throw $Message} }
function Sequence-WriteJson([string]$Path,$Value) {
	$text=ConvertTo-Json -InputObject $Value -Depth 80
	[IO.File]::WriteAllText($Path+'.pending',$text,[Text.UTF8Encoding]::new($false))
	[IO.File]::Move($Path+'.pending',$Path,$true)
}
function Sequence-Read([string]$Path) {
	$stream=[IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
	$reader=[IO.StreamReader]::new($stream)
	try{return $reader.ReadToEnd()|ConvertFrom-Json -AsHashtable}finally{$reader.Dispose()}
}
function Sequence-ApproveEditorBootstrap($Before,$After,[string]$SceneSidecar) {
	# First startup writes the generated script project and import sidecars.
	# Bind their exact post-boot bytes and reject any authored or cooked change.
	$allowed=@('Assembly-CSharp.csproj',$SceneSidecar,'Assets/Scripts/GameViewTemporalSequenceFixture.cs.meta')
	$old=@{};foreach($file in $Before.files){$old[$file.path]=$file.sha256}
	$new=@{};foreach($file in $After.files){$new[$file.path]=$file.sha256}
	foreach($path in (@($old.Keys)+@($new.Keys)|Sort-Object -Unique)){
		if($old[$path] -ceq $new[$path]){continue}
		Sequence-Require ($path -cin $allowed -and $new.ContainsKey($path)) "Prepared input changed during editor bootstrap: $path"
		@{path=$path;beforeSha256=$old[$path];afterSha256=$new[$path]}
	}
}
function Sequence-Start([string]$Executable,[string[]]$Arguments,[string]$Root,[hashtable]$Environment) {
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
function Sequence-Stop($Owner) {
	$forced=$false
	try {if(!$Owner.process.HasExited){$null=$Owner.process.CloseMainWindow();if(!$Owner.process.WaitForExit(10000)){$forced=$true;$Owner.process.Kill($true);$Owner.process.WaitForExit()}}
		$null=$Owner.outTask.GetAwaiter().GetResult();$null=$Owner.errTask.GetAwaiter().GetResult()
		return @{forcedTermination=$forced;exitCode=$Owner.process.ExitCode}
	}finally{$Owner.out.Dispose();$Owner.err.Dispose();$Owner.process.Dispose()}
}
function Sequence-Tool([int]$Port,[string]$Name,[hashtable]$Arguments=@{},[int]$Timeout=10) {
	$body=@{jsonrpc='2.0';id=[guid]::NewGuid().ToString('N');method='tools/call';params=@{name=$Name;arguments=$Arguments}}|ConvertTo-Json -Depth 50 -Compress
	$r=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' -Body $body -TimeoutSec $Timeout
	Sequence-Require ($null  -eq  $r.PSObject.Properties['error']) 'Owned matrix editor returned a JSON-RPC error.'
	$text=@($r.result.content|Where-Object type   -CEQ   'text');Sequence-Require ($text.Count  -eq  1) 'Native tool envelope is ambiguous.'
	$reply=$text[0].text|ConvertFrom-Json -AsHashtable;Sequence-Require $reply.ok "Native tool failed: $Name"
	return $reply.data
}
function Sequence-ExportedLauncher([string]$Evidence,[string]$Package) {
	# The CLI derives the executable name from the project directory. Resolve
	# the official export result and require both files in this exact package.
	$result=Sequence-Read (Join-Path $Evidence 'export-result.json')
	$archive=[IO.Path]::GetFullPath($result.package.archivePath)
	Sequence-Require ($result.success -and [IO.Path]::GetDirectoryName($archive) -ieq $Package -and (Test-Path -LiteralPath $archive -PathType Leaf)) 'Real export did not publish an archive in its owned package.'
	$executable=[IO.Path]::ChangeExtension($archive,'.exe')
	Sequence-Require (Test-Path -LiteralPath $executable -PathType Leaf) 'Normal export launcher is absent.'
	return $executable
}

Sequence-Require (!(Test-Path $OutputDirectory)) 'Sequence collection root must be fresh.'
$install=(Resolve-Path $InstallRoot).Path;$source=(Resolve-Path $SourceProject).Path
$root=[IO.Path]::GetFullPath($OutputDirectory);$null=[IO.Directory]::CreateDirectory($root)
$originalPlan=Join-Path (Resolve-Path $PlanDirectory).Path 'sequence-plan.json';$lane=Join-Path $root 'evidence';$null=[IO.Directory]::CreateDirectory($lane)
Copy-Item -LiteralPath $originalPlan -Destination (Join-Path $lane 'sequence-plan.json')
$plan=Sequence-Read (Join-Path $lane 'sequence-plan.json');$hostType=$plan.hostType
Sequence-Require ($hostType -cin @('EditorGameView','ExportedRuntime')) 'Unknown sequence host.'
$prepare=Join-Path $PSScriptRoot 'New-GameViewTemporalSequenceProject.ps1'
$buildDigest=Get-SequenceBuildDigest $install
$fixtureDigest=Get-SequencePayloadDigest $PSScriptRoot @('New-GameViewTemporalSequenceProject.ps1','../../Fixtures/PostProcessing/Scripts/GameViewTemporalSequenceFixture.cs','../../Fixtures/PostProcessing/MovingEdgesPoses.json')
$sourceDigest=Get-SequencePreparedDigest $source
$cacheLock=$null;$cache=$null;$cacheReused=$false
try {
$storage=$root
if($ReuseDirectory){
 $storage=[IO.Path]::GetFullPath($ReuseDirectory)
 # A durable exclusive lock prevents concurrent boots or exports from sharing
 # project compiler outputs. The lock file is intentionally retained on disk.
 Sequence-Require ($storage -ine $root -and !$root.StartsWith($storage.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and !$storage.StartsWith($root.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and !$storage.StartsWith($source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and $storage -ine $source) 'ReuseDirectory must be separate from source and evidence.'
 $null=[IO.Directory]::CreateDirectory($storage)
 $cacheLock=[IO.File]::Open((Join-Path $storage 'sequence-cache.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
 $cachePath=Join-Path $storage 'sequence-cache.json'
 if(Test-Path -LiteralPath $cachePath){
  $cache=Sequence-Read $cachePath
  Sequence-Require ($cache.schemaVersion -eq 1 -and $cache.hostType -ceq $hostType -and $cache.sourceProject -ieq $source -and $cache.installRoot -ieq $install) 'Reuse cache host/source/install identity differs.'
  Assert-SequenceDigest $cache.sourceDigest $sourceDigest 'Source inputs'
  Assert-SequenceDigest $cache.buildDigest $buildDigest 'Installed engine'
  Assert-SequenceDigest $cache.fixtureDigest $fixtureDigest 'Fixture/preparer'
  Sequence-Require ($cache.inputManifestSha256 -ceq (Get-FileHash (Join-Path $storage 'input/sequence-project.json') -Algorithm SHA256).Hash.ToLowerInvariant()) 'Cached project manifest changed.'
  $cacheReused=$true
 }else{Sequence-Require (!(Test-Path (Join-Path $storage 'input'))) 'Incomplete reuse cache; use a fresh directory.'}
}
if(!$cacheReused){& $prepare -SourceProject $source -InstallRoot $install -OutputDirectory (Join-Path $storage 'input') -PlanDirectory $lane | Out-Null}
$input=Sequence-Read (Join-Path $storage 'input/sequence-project.json')
Sequence-Require ([IO.Path]::GetFullPath($input.project) -ieq (Join-Path $storage 'input/Project')) 'Prepared project path is outside owned storage.'
$preparedDigest=Get-SequencePreparedDigest $input.project
if($cacheReused){Assert-SequenceDigest $cache.preparedDigest $preparedDigest 'Prepared payload'}
elseif($ReuseDirectory){
 $cache=@{schemaVersion=1;hostType=$hostType;sourceProject=$source;installRoot=$install;sourceDigest=$sourceDigest;buildDigest=$buildDigest;fixtureDigest=$fixtureDigest;preparedDigest=$preparedDigest;inputManifestSha256=(Get-FileHash (Join-Path $storage 'input/sequence-project.json') -Algorithm SHA256).Hash.ToLowerInvariant();editorAssembly=$null;export=$null}
 Sequence-WriteJson $cachePath $cache
}
# Cached environment points at its original evidence root; each fresh boot must
# read this run's exact immutable plan and write only this run's artifacts.
$input.planPath=Join-Path $lane 'sequence-plan.json';$input.planSha256=(Get-FileHash $input.planPath -Algorithm SHA256).Hash.ToLowerInvariant()
$input.environment=@{TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT=$lane;TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_RUN_NONCE=$plan.runNonce;TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE=$hostType}
$manifest=@{schemaVersion=1;fixtureId='game-view-temporal-sequence-collection-v1';status='Unverified';qualificationComplete=$false;qualityPassed=$false;
 runNonce=$plan.runNonce;hostType=$hostType;caseId=$plan.caseId;planSha256=(Get-FileHash (Join-Path $lane 'sequence-plan.json') -Algorithm SHA256).Hash.ToLowerInvariant();
 project=$input;reuse=@{enabled=[bool]$ReuseDirectory;reused=$cacheReused;directory=$(if($ReuseDirectory){$storage}else{$null})};installedBuildDigest=$buildDigest;preparedPayloadDigest=$preparedDigest;fixtureDigest=$fixtureDigest;sourceDigest=$sourceDigest;nativeEvidence=@();reason='Native completed sequence and independent paired image scores remain required.'}
Sequence-WriteJson (Join-Path $root 'collection.json') $manifest
if($PrepareOnly){$manifest|ConvertTo-Json -Depth 12;return}
$envs=@{};foreach($key in $input.environment.Keys){$envs[$key]=$input.environment[$key]};$envs.TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'
$logs=Join-Path $root 'host';$null=[IO.Directory]::CreateDirectory($logs);$exe=Join-Path $install 'Editor/TerraEngine-Editor.exe';$arguments=@('--project',$input.project)
if($hostType -ceq 'ExportedRuntime'){
 $exportLogs=Join-Path $storage 'export';$package=Join-Path $storage 'Package'
 if($cacheReused -and $null -ne $cache.export){
  Assert-SequenceDigest $cache.export.payloadDigest (Get-SequencePayloadDigest $package @('.') @('.exe','.dll','.tepak','.spv','.tspf','.pak','.bin','.dat','.config','.json')) 'Exported package'
  $exe=Sequence-ExportedLauncher $exportLogs $package
 }else{
  Sequence-Require (!(Test-Path -LiteralPath $package) -and !(Test-Path -LiteralPath $exportLogs)) 'Incomplete export cache; use a fresh ReuseDirectory.'
  $null=[IO.Directory]::CreateDirectory($exportLogs)
  $export=Sequence-Start (Join-Path $install 'Editor/TerraEngine-Export.exe') @('--project',$input.project,'--profile',$input.profile,'--output',$package,'--evidence',$exportLogs,'--run-id',$plan.runNonce) $exportLogs @{}
  try{Sequence-Require ($export.process.WaitForExit(900000)) 'Sequence export deadline expired.';Sequence-Require ($export.process.ExitCode -eq 0) 'Normal installed sequence export failed.'}finally{$manifest.exportLifecycle=Sequence-Stop $export}
  $exe=Sequence-ExportedLauncher $exportLogs $package
  if($ReuseDirectory){
   Assert-SequenceDigest $cache.preparedDigest (Get-SequencePreparedDigest $input.project) 'Prepared payload after export'
   $cache.export=@{payloadDigest=(Get-SequencePayloadDigest $package @('.') @('.exe','.dll','.tepak','.spv','.tspf','.pak','.bin','.dat','.config','.json'));resultSha256=(Get-FileHash (Join-Path $exportLogs 'export-result.json') -Algorithm SHA256).Hash.ToLowerInvariant()}
   Sequence-WriteJson $cachePath $cache
  }
 }
 $manifest.packageDigest=Get-SequencePayloadDigest $package @('.') @('.exe','.dll','.tepak','.spv','.tspf','.pak','.bin','.dat','.config','.json')
 $manifest.exportResultSha256=(Get-FileHash (Join-Path $exportLogs 'export-result.json') -Algorithm SHA256).Hash.ToLowerInvariant()
 if($cacheReused -and $null-ne$cache.export){Sequence-Require ($manifest.exportResultSha256 -ceq $cache.export.resultSha256) 'Cached export result changed.'}
 $arguments=@()
}else{
 Sequence-Require ($hostType -ceq 'EditorGameView') 'Unknown sequence host.'
 Sequence-Require (@(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Sequence editor port is already owned.'
 $reuseAssembly=$ReuseDirectory -and $null-ne$cache.editorAssembly
 $sceneSidecar="$($input.scene).meta"
 $sceneAssetId=if($ReuseDirectory -and (Test-Path -LiteralPath $sceneSidecar)){(Sequence-Read $sceneSidecar).guid}else{$null}
 if($reuseAssembly){Assert-SequenceDigest $cache.editorAssembly (Get-SequencePayloadDigest $input.project @('Build/Assembly-CSharp') @('.dll','.json')) 'Prepared managed assembly'}
 $prefs=Join-Path $logs 'preferences.json';Sequence-WriteJson $prefs @{recentProjects=@();autoBuildScripts=(!$reuseAssembly);editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$McpPort;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true}
 $envs.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
}
$manifest.executableSha256=(Get-FileHash $exe -Algorithm SHA256).Hash.ToLowerInvariant();$owner=Sequence-Start $exe $arguments $logs $envs
$manifest.processOwner=@{pid=$owner.process.Id;startTimeUtc=$owner.process.StartTime.ToUniversalTime().ToString('O');executable=$exe;arguments=$arguments}
Sequence-WriteJson (Join-Path $root 'collection.json') $manifest
try{
 $clock=[Diagnostics.Stopwatch]::StartNew();$entered=$hostType -ceq 'ExportedRuntime';$last=$null
 while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds){
  Sequence-Require (!$owner.process.HasExited) 'Normal sequence host exited before completion.'
  if(!$entered){
   try{$listener=@(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue);if($listener.Count-eq1-and$listener[0].OwningProcess-eq$owner.process.Id){$state=Sequence-Tool $McpPort 'project.state';if($state.hasProject-and[IO.Path]::GetFullPath($state.projectRoot)-ieq$input.project-and!$state.assetImportsActive){$null=Sequence-Tool $McpPort 'play.enter' @{expectedState='stopped'};$entered=$true}}}catch{}
  }
  $observation=Join-Path $lane 'sequence-observation.json'
  if(Test-Path $observation){$last=Sequence-Read $observation;Sequence-Require ($last.runNonce-ceq$plan.runNonce-and$last.hostType-ceq$hostType-and$last.planSha256-ceq$manifest.planSha256) 'Sequence observation identity differs.'
   if($last.status-ceq'Failed'){throw $last.failure};if($last.status-ceq'Rejected'){$manifest.reason='Actual graphics request rejected: '+$last.receipt.reason;break}
   if($last.status-ceq'Collected'){Sequence-Require ($last.completedStepCount-eq$plan.steps.Count) 'Sequence completion count differs.'
    foreach($step in $plan.steps){$file=Join-Path $lane ('sequence-native-'+$step.permitId+'.json');$native=Sequence-Read $file
     Sequence-Require ($native.status-ceq'Completed'-and$native.runNonce-ceq$plan.runNonce-and$native.bootId-ceq$last.bootId-and$native.permitId-ceq$step.permitId-and$native.poseSha256-ceq$step.poseSha256-and$native.planSha256-ceq$manifest.planSha256) 'Native completed step identity differs.'
     $manifest.nativeEvidence+=@{permitId=$step.permitId;path=('evidence/'+[IO.Path]::GetFileName($file));sha256=(Get-FileHash $file -Algorithm SHA256).Hash.ToLowerInvariant()}
    }
    Sequence-Require (![string]::IsNullOrWhiteSpace($last.bootId)) 'Managed boot identity is missing.';if($ReuseDirectory -and $cache.ContainsKey('lastBootId')){Sequence-Require ($last.bootId -cne $cache.lastBootId) 'Managed boot identity was reused.'};$manifest.bootId=$last.bootId;$manifest.collectionStatus='CollectedNormalSequence';$manifest.reason='Actual normal sequence collected; paired current-only/reset/AA scoring remains required.';break
   }
  };Start-Sleep -Milliseconds 50
 }
 if($null-eq$last-or$last.status-cnotin@('Collected','Rejected')){$partial=@(Get-ChildItem -LiteralPath $lane -Filter 'sequence-native-*.json' -File).Count;$manifest.partialNativeReceiptCount=$partial;throw ("Normal sequence deadline expired without genuine terminal observation; retained $partial native step receipt files of "+$plan.steps.Count+'.')}
}catch{$manifest.reason=$_.Exception.Message;$manifest.collectionStatus='FailedCollection';throw}
finally{$manifest.hostLifecycle=Sequence-Stop $owner;Sequence-WriteJson (Join-Path $root 'collection.json') $manifest}
# Pin the real first editor compilation only after that owned boot terminates.
# Later rows disable autobuild and verify these exact managed artifacts instead.
if($ReuseDirectory -and $hostType -ceq 'EditorGameView'){
 $finalPrepared=Get-SequencePreparedDigest $input.project
 $assembly=Get-SequencePayloadDigest $input.project @('Build/Assembly-CSharp') @('.dll','.json')
 Sequence-Require (Test-Path (Join-Path $input.project 'Build/Assembly-CSharp/Assembly-CSharp.dll')) 'Real editor managed output is absent; cache was not qualified.'
 if($null-ne$cache.editorAssembly){
  Assert-SequenceDigest $cache.preparedDigest $finalPrepared 'Prepared payload after editor boot'
  Assert-SequenceDigest $cache.editorAssembly $assembly 'Prepared managed assembly'
 }else{
  Sequence-Require (!$manifest.hostLifecycle.forcedTermination -and $manifest.hostLifecycle.exitCode -eq 0) 'Editor bootstrap did not exit cleanly.'
  if($sceneAssetId){Sequence-Require ((Sequence-Read $sceneSidecar).guid -ceq $sceneAssetId) 'Editor bootstrap changed the existing scene asset identity.'}
  $relativeSidecar=[IO.Path]::GetRelativePath($input.project,$sceneSidecar).Replace('\','/')
  $manifest.editorBootstrapChanges=@(Sequence-ApproveEditorBootstrap $cache.preparedDigest $finalPrepared $relativeSidecar)
  $cache.preparedDigest=$finalPrepared;$cache.editorAssembly=$assembly;Sequence-WriteJson $cachePath $cache
  $manifest.preparedPayloadDigest=$finalPrepared
 }
 $manifest.editorAssemblyDigest=$assembly
 Sequence-WriteJson (Join-Path $root 'collection.json') $manifest
}
if($ReuseDirectory -and $manifest.ContainsKey('bootId')){$cache.lastBootId=$manifest.bootId;Sequence-WriteJson $cachePath $cache}
$manifest|ConvertTo-Json -Depth 16
} finally {
 if($null-ne$cacheLock){$cacheLock.Dispose()}
}
