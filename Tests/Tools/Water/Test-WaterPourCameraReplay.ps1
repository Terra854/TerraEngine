#requires -Version 7.4
<#
Pure checks of a prepared and compiled disposable moving Pour project. This
loads only managed assemblies; it never invokes native callbacks or starts apps.
Example: ./Test-WaterPourCameraReplay.ps1 -PlanPath <pour-control-plan.json>
#>
[CmdletBinding()]param([Parameter(Mandatory)][string]$PlanPath)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
$p=Get-Content -LiteralPath $PlanPath -Raw|ConvertFrom-Json -AsHashtable
function Need($v,[string]$why){if(!$v){throw $why}}
[AppContext]::SetSwitch('System.Text.Json.JsonSerializer.IsReflectionEnabledByDefault',$false)
Need (![System.Text.Json.JsonSerializer]::IsReflectionEnabledByDefault) 'Writer test requires reflection-disabled JSON'
Need ($p.cameraReplay.inputDefinition.schedule -cin @('WaterTick','ManagedPoseObservation')) 'Unknown planned schedule'
foreach($pin in $p.inputs){Need ((Get-FileHash (Join-Path $p.project $pin.path) -Algorithm SHA256).Hash.ToLowerInvariant() -ceq $pin.sha256) ('Copied source drift: '+$pin.path)}
$null=[Reflection.Assembly]::LoadFrom((Join-Path $p.project 'Build/Assembly-CSharp/References/TerraEngine.CSharp.dll'))
$assembly=[Reflection.Assembly]::LoadFrom((Join-Path $p.project 'Build/Assembly-CSharp/Assembly-CSharp.dll'))
$type=$assembly.GetType('WaterPourCameraReplayFixture',$true)
$flags=[Reflection.BindingFlags]'NonPublic,Static,Instance'
$index=$type.GetMethod('PoseIndex',$flags)
$cases=@(@(0,0),@(79,0),@(80,0),@(83,0),@(84,1),@(87,1),@(88,2),@(91,2),@(92,0),@(300,1),@(304,2))
foreach($c in $cases){Need ($index.Invoke($null,@([uint64]$c[0],[uint64]80,[uint32]4)) -eq $c[1]) ('Actual schedule differs at '+$c[0])}
$before=Get-Content (Join-Path $p.root $p.cameraReplay.beforeBytes.path) -Raw|ConvertFrom-Json -AsHashtable
$after=Get-Content (Join-Path $p.project $p.scene) -Raw|ConvertFrom-Json -AsHashtable
$camera=@($after.objects|Where-Object {$_.components.Contains('CameraComponent')})[0]
Need ($camera.components.Contains('Script')) 'Missing actual copied camera binding'
$null=$camera.components.Remove('Script')
Need (($before|ConvertTo-Json -Depth 100 -Compress) -ceq ($after|ConvertTo-Json -Depth 100 -Compress)) 'Camera binding changed other authored data'
# Call the actual Utf8JsonWriter publication method with no gameplay/native
# fields. These files are clearly synthetic writer tests, never native evidence.
$out=Join-Path $p.root ('camera-writer-pure-'+[guid]::NewGuid().ToString('N'));$null=New-Item -ItemType Directory $out
$instance=[Activator]::CreateInstance($type)
foreach($pair in @(@('_root',$out),@('_nonce','pure-writer-test'),@('_host','PureContractTest'),@('_hash',$p.cameraReplay.input.sha256))){$type.GetField($pair[0],$flags).SetValue($instance,$pair[1])}
$publish=$type.GetMethod('Publish',$flags)
$publish.Invoke($instance,@('contract','PureContractTest','Writer only',$null))|Out-Null
$files=@(Get-ChildItem $out -File -Filter '*.json');Need ($files.Count -eq 1) 'Actual writer did not publish exactly once'
$row=Get-Content $files[0].FullName -Raw|ConvertFrom-Json -AsHashtable
Need ($row.proofScope -ceq 'CopiedManagedOwners' -and $row.status -ceq 'PureContractTest' -and !$row.Contains('nativeConsumedFrame')) 'Writer fabricated native evidence'
$refused=$false;try{$publish.Invoke($instance,@('contract','PureContractTest','Duplicate',$null))|Out-Null}catch{$refused=$true}
Need $refused 'Create-once writer overwrote its checkpoint'
$saved=@{};foreach($key in @('TERRAENGINE_WATER_POUR_CAMERA_PLAN','TERRAENGINE_WATER_POUR_CAMERA_PLAN_SHA256','TERRAENGINE_WATER_POUR_CONTROL_ROOT','TERRAENGINE_WATER_POUR_CONTROL_RUN_NONCE','TERRAENGINE_WATER_POUR_CONTROL_HOST_TYPE')){$saved[$key]=[Environment]::GetEnvironmentVariable($key,'Process')}
try{
	$env:TERRAENGINE_WATER_POUR_CONTROL_RUN_NONCE=[guid]::NewGuid().ToString('N');$env:TERRAENGINE_WATER_POUR_CONTROL_HOST_TYPE='ExportedRuntime'
	foreach($kind in @('HashMismatch','UnknownSchedule','UnboundedHold')){
		$badRoot=Join-Path $out $kind;$null=New-Item -ItemType Directory $badRoot
		$bad=$p.cameraReplay.inputDefinition.Clone();if($kind -ceq 'UnknownSchedule'){$bad.schedule='Unknown'};if($kind -ceq 'UnboundedHold'){$bad.holdWaterTicks=0}
		$badPath=Join-Path $badRoot 'input.json';[IO.File]::WriteAllText($badPath,($bad|ConvertTo-Json -Depth 10),[Text.UTF8Encoding]::new($false))
		$env:TERRAENGINE_WATER_POUR_CONTROL_ROOT=$badRoot;$env:TERRAENGINE_WATER_POUR_CAMERA_PLAN=$badPath
		$env:TERRAENGINE_WATER_POUR_CAMERA_PLAN_SHA256=if($kind -ceq 'HashMismatch'){'0'*64}else{(Get-FileHash $badPath -Algorithm SHA256).Hash.ToLowerInvariant()}
		$badInstance=[Activator]::CreateInstance($type);$type.GetMethod('OnStart').Invoke($badInstance,@())|Out-Null
		$failure=@(Get-ChildItem (Join-Path $badRoot 'PourCamera') -File -Filter '*terminal.json');Need ($failure.Count -eq 1) ('Missing real fail-closed receipt: '+$kind)
		$failureRow=Get-Content $failure[0].FullName -Raw|ConvertFrom-Json -AsHashtable;Need ($failureRow.status -ceq 'Failed') ('Invalid input accepted: '+$kind)
	}
}finally{foreach($key in $saved.Keys){[Environment]::SetEnvironmentVariable($key,$saved[$key],'Process')}}
Write-Output ('PASS: '+$cases.Count+' actual schedule cases, exact source-preservation, input pins, reflection-disabled create-once writer/duplicate refusal, 3 actual controller input rejections. No native runtime proof.')
