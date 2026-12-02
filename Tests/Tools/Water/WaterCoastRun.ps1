#requires -Version 7.4
<#
Prepare a new installed ordinary Game-view Coast measurement project. -Execute
is the explicit parent-controlled native launch; otherwise no process runs.
Example:
	$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1'
	./Tests/Tools/Water/WaterCoastRun.ps1 -InstallRoot <Testing/Build>
		-OutputDirectory <fresh root> -Control long -AdapterUuid <32hex>
		-Port 43274 -WindowMode Foreground -Execute
Run short separately, then pass both completed.json sets to the same packet plan
for the actual envelope-speed comparison. No engine build/install is performed.
#>
[CmdletBinding()]param([Parameter(Mandatory)][string]$InstallRoot,[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][ValidateSet('long','short','shore')][string]$Control,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
	[ValidateRange(1024,65535)][int]$Port=43274,[ValidateSet('Hidden','Foreground')][string]$WindowMode='Hidden',
	[string]$Python='python',[string]$Recipe,[switch]$Execute)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
function Need($v,[string]$why){if(!$v){throw $why}}
$install=(Resolve-Path $InstallRoot).Path;$root=[IO.Path]::GetFullPath($OutputDirectory)
# Optional additive physical-section recipes are pinned in the project manifest;
# the original default measurement route and its source bytes stay unchanged.
$projectArguments=@((Join-Path $PSScriptRoot 'WaterCoastPacketProject.py'),'--install-root',$install,'--output',$root,'--control',$Control)
if($Recipe){$projectArguments+=@('--recipe',(Resolve-Path -LiteralPath $Recipe).Path)}
$projectText=& $Python @projectArguments
Need ($LASTEXITCODE -eq 0) 'Actual source project preparation failed';$plan=($projectText -join "`n")|ConvertFrom-Json -AsHashtable -Depth 100
$lane=Join-Path $root 'EditorGameView';$null=[IO.Directory]::CreateDirectory($lane)
$files=Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force -PassThru
function Write-LaunchJson([string]$path,$value){& $files {param($p,$v) Write-WaterProbeJson $p $v} $path $value}
$prefs=Join-Path $lane 'preferences.json';Write-LaunchJson $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true}
$environment=@{TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1';TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS='1';TERRAENGINE_WATER_VULKAN_UUID=$AdapterUuid;TERRAENGINE_WATER_OUTPUT_ROOT=$lane;TERRAENGINE_WATER_VISIBLE_QUERY_ROOT=$lane;TERRAENGINE_WATER_COAST_CLOCK_ROOT=$lane;TERRAENGINE_WATER_VISIBLE_RUN_NONCE=$plan.runNonce;TERRAENGINE_WATER_VISIBLE_BOOT_ID=$plan.bootId;TERRAENGINE_WATER_VISIBLE_HOST_TYPE='EditorGameView';TERRAENGINE_WATER_VISIBLE_LEVEL_SHA256=$plan.sceneSha256;TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1';TERRAENGINE_GRAPHICS_FIXTURE_DATA_ROOT=(Join-Path $lane 'SaveData')}
$launch=@{schemaVersion=1;fixtureId='water-coast-installed-launch-v1';status='PreparedOnly';acceptance='Unverified';environment=$environment;port=$Port;windowMode=$WindowMode;process=$null;cleanup=$null;failure=$null};$launchPath=Join-Path $root 'coast-launch.json';Write-LaunchJson $launchPath $launch
if(!$Execute){Write-Output $launchPath;return}
Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1' -and $AdapterUuid -cne ('0'*32)) 'Native launch requires explicit opt-in and actual nonzero Vulkan UUID'
Need (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Requested MCP port is already owned'
$owner=$null;$hosts=Import-Module (Join-Path $PSScriptRoot 'WaterProbeHosts.psm1') -Force -PassThru
try{
	# Compile only the disposable script project with the bundled SDK/facade.
	& (Join-Path $install 'Editor/DotNet/dotnet.exe') build (Join-Path $plan.project 'Assembly-CSharp.csproj') --nologo --verbosity minimal -p:UseSharedCompilation=false -nodeReuse:false
	Need ($LASTEXITCODE -eq 0) 'Installed managed fixture did not compile'
	$layout=Join-Path $install 'Editor/Project/Templates/UserSettings';if((Test-Path $layout)-and !(Test-Path (Join-Path $plan.project 'UserSettings'))){Copy-Item -LiteralPath $layout -Destination (Join-Path $plan.project 'UserSettings') -Recurse}
	$start=[Diagnostics.ProcessStartInfo]::new((Join-Path $install 'Editor/TerraEngine-Editor.exe'));$start.UseShellExecute=$false;$start.WorkingDirectory=Join-Path $install 'Editor';$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true;$start.WindowStyle=if($WindowMode -ceq 'Foreground'){[Diagnostics.ProcessWindowStyle]::Normal}else{[Diagnostics.ProcessWindowStyle]::Hidden}
	foreach($key in @($start.Environment.Keys)){if($key.StartsWith('TERRAENGINE_WATER_') -or $key.StartsWith('TERRAENGINE_GAME_VIEW_GRAPHICS_') -or $key.StartsWith('TERRAENGINE_RENDERER_EFFICIENCY_')){$null=$start.Environment.Remove($key)}}
	foreach($key in $environment.Keys){$start.Environment[$key]=$environment[$key]};$start.ArgumentList.Add('--project');$start.ArgumentList.Add($plan.project)
	$stdout=[IO.File]::Open((Join-Path $lane 'stdout.log'),'CreateNew','Write','Read');$stderr=[IO.File]::Open((Join-Path $lane 'stderr.log'),'CreateNew','Write','Read')
	try{$child=[Diagnostics.Process]::Start($start);$owner=@{process=$child;stdout=$stdout;stderr=$stderr;copyOut=$child.StandardOutput.BaseStream.CopyToAsync($stdout);copyErr=$child.StandardError.BaseStream.CopyToAsync($stderr)}}catch{$stdout.Dispose();$stderr.Dispose();throw}
	$launch.process=@{pid=$child.Id;startUtc=$child.StartTime.ToUniversalTime().ToString('o')};$launch.status='Running';Write-LaunchJson $launchPath $launch
	# The attach collector owns only Play/clock requests and checks this exact
	# process identity before every MCP operation. This launcher alone closes it.
	& (Join-Path $PSScriptRoot 'WaterCoastCapture.ps1') -ProjectPlan (Join-Path $root 'coast-project.json') -LaneDirectory $lane -ProcessId $child.Id -ProcessStartUtc $launch.process.startUtc -Port $Port -Python $Python -Execute
	$launch.status='ObservedOwnedNativeCollection'
}catch{$launch.status='Failed';$launch.failure=$_.Exception.Message;throw}
finally{if($owner){$launch.cleanup=& $hosts {param($o) Close-WaterHost $o} $owner;if($launch.cleanup.forced -or $launch.cleanup.exitCode -ne 0){$launch.status='Failed';$launch.failure=[string]$launch.failure+'; owned process did not close normally'}};Write-LaunchJson $launchPath $launch}
