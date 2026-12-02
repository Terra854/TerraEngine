# Pure readiness protocol regression; mock native rows are not app evidence.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
Import-Module (Join-Path (Split-Path $PSScriptRoot -Parent) 'WaterPerformanceReplay.psm1') -Force
$script:n=0
function Check($v){if(!$v){throw 'Readiness mock check failed'};++$script:n}
$expected=@{runNonce='run';runId='pool-pair-1-on';bootId='boot';startupScene='Scenes/Plunge.tescene';waterEnabled=$true}
function Row([string]$Frame,[string]$Present,[string]$Complete){
	return @{kind='water-performance-frame-completed';schemaVersion=1;runNonce='run';runId='pool-pair-1-on';bootId='boot';startupScenePath='Scenes/Plunge.tescene';frame=$Frame;renderer='1';backend='1';view='2';sceneGeneration='1';settingsRevision='1';sourceTarget='1';presentationTarget='1';submitSerial=$Frame;completionSerial=$Frame;resourceRequestEpoch='1';width=1920;height=1080;aaMode=0;upscalingMode=0;opaqueRateAttachment=$false;outputKind=2;queuePresentResult=0;resourcesQualified=$true;expectedAssetSetQualified=$true;pipelinesQualified=$true;pendingAssetRequests='0';physicalAssetTasks='0';pendingGpuUploads='0';pendingPipelines='0';actualPreparedDrawCount='3';expectedDrawCount='3';monotonicPresentNs=$Present;monotonicCompletionNs=$Complete;residencyReadySinceNs='2000000000';waterEnabled=$true;waterRecorded=$true;waterTriangles='8'}
}
$a=Row '10' '1000000000' '2000000000';$b=Row '11' '32000000000' '33000000000'
$r=Get-WaterPerformanceWarmupEvidence -Rows @($a,$b) -Expected $expected;Check ($r.status -ceq 'ObservedNativeCompletedWarmup');Check ($r.nativeWarmSeconds -eq 30)
$r=Get-WaterPerformanceWarmupEvidence -Rows @($a) -Expected $expected;Check ($r.status -ceq 'Unverified')
$gap=$b.Clone();$gap.frame='12'
$r=Get-WaterPerformanceWarmupEvidence -Rows @($a,$gap) -Expected $expected;Check ($r.status -ceq 'Unverified')
foreach($change in @(@{key='bootId';value='wrong'},@{key='backend';value='2'},@{key='sceneGeneration';value='2'},@{key='pendingAssetRequests';value='1'},@{key='physicalAssetTasks';value='1'},@{key='pendingGpuUploads';value='1'},@{key='pendingPipelines';value='1'},@{key='expectedAssetSetQualified';value=$false},@{key='pipelinesQualified';value=$false},@{key='waterRecorded';value=$false},@{key='waterTriangles';value='0'},@{key='expectedDrawCount';value='0'},@{key='startupScenePath';value='Scenes/Other.tescene'},@{key='monotonicPresentNs';value='31999999999'},@{key='completionSerial';value='0'})){
	$bad=$b.Clone();$bad[$change.key]=$change.value;$r=Get-WaterPerformanceWarmupEvidence -Rows @($a,$bad) -Expected $expected;Check ($r.status -ceq 'Unverified')
}
$busy=Row '10' '15000000000' '16000000000';$busy.pendingAssetRequests='1';$r=Get-WaterPerformanceWarmupEvidence -Rows @($a,$busy,$b) -Expected $expected;Check ($r.status -ceq 'Unverified')
$dryExpected=$expected.Clone();$dryExpected.waterEnabled=$false;$da=$a.Clone();$db=$b.Clone();foreach($row in @($da,$db)){$row.waterEnabled=$false;$row.waterRecorded=$false;$row.waterTriangles='0'}
$r=Get-WaterPerformanceWarmupEvidence -Rows @($da,$db) -Expected $dryExpected;Check ($r.status -ceq 'ObservedNativeCompletedWarmup')
foreach($row in @($da,$db)){$row.sourceTarget='0';$row.directToPresentation=$true;$row.rasterTarget=$row.presentationTarget}
$r=Get-WaterPerformanceWarmupEvidence -Rows @($da,$db) -Expected $dryExpected;Check ($r.status -ceq 'ObservedNativeCompletedWarmup')
$dryWrong=$db.Clone();$dryWrong.rasterTarget='7'
$r=Get-WaterPerformanceWarmupEvidence -Rows @($da,$dryWrong) -Expected $dryExpected;Check ($r.status -ceq 'Unverified')
$wetMissingSource=$b.Clone();$wetMissingSource.sourceTarget='0';$wetMissingSource.directToPresentation=$true;$wetMissingSource.rasterTarget=$wetMissingSource.presentationTarget
$r=Get-WaterPerformanceWarmupEvidence -Rows @($a,$wetMissingSource) -Expected $expected;Check ($r.status -ceq 'Unverified')
# Preserve the one-nanosecond boundary at epochs above IEEE754 exact integers.
$ha=$a.Clone();$hb=$b.Clone();$ha.monotonicPresentNs='1000000001000000000';$ha.monotonicCompletionNs='1000000002000000000';$ha.residencyReadySinceNs='1000000002000000000';$hb.monotonicPresentNs='1000000031999999999';$hb.monotonicCompletionNs='1000000033000000000';$hb.residencyReadySinceNs=$ha.residencyReadySinceNs
$r=Get-WaterPerformanceWarmupEvidence -Rows @($ha,$hb) -Expected $expected;Check ($r.status -ceq 'Unverified')
$hb.monotonicPresentNs='1000000032000000000';$r=Get-WaterPerformanceWarmupEvidence -Rows @($ha,$hb) -Expected $expected;Check ($r.status -ceq 'ObservedNativeCompletedWarmup')
# Exercise the maintained unary-array trace reader shape used by the live wait
# loop; wrapping its result in @() would hide every row behind a nested array.
Import-Module (Join-Path (Split-Path $PSScriptRoot -Parent) 'WaterPoolReplay.psm1')
$temp=Join-Path ([IO.Path]::GetTempPath()) ('water-readiness-mock-'+[guid]::NewGuid().ToString('N')+'.log')
try{
	[IO.File]::WriteAllLines($temp,@(('WATER_NATIVE '+($a|ConvertTo-Json -Compress)),('WATER_NATIVE '+($b|ConvertTo-Json -Compress))))
	$rows=Read-WaterPoolTrace $temp;Check ($rows.Count -eq 2)
	$r=Get-WaterPerformanceWarmupEvidence -Rows $rows -Expected $expected;Check ($r.status -ceq 'ObservedNativeCompletedWarmup')
	$first='WATER_NATIVE '+($a|ConvertTo-Json -Compress)
	$second='WATER_NATIVE '+($b|ConvertTo-Json -Compress)
	[IO.File]::WriteAllText($temp,$first+"`n"+$second.Substring(0,40))
	$calls=[int[]]@(0)
	$completeRow={
		if(++$calls[0] -eq 2){[IO.File]::AppendAllText($temp,$second.Substring(40)+"`n")}
	}.GetNewClosure()
	$r=Wait-WaterPerformanceWarmup -Player (Get-Process -Id $PID) -TracePath $temp -Expected $expected `
		-WaterToolRoot (Split-Path $PSScriptRoot -Parent) -TimeoutSeconds 2 -ObserveHealth $completeRow
	Check ($r.status -ceq 'ObservedNativeCompletedWarmup' -and $calls[0] -ge 2)
}finally{[IO.File]::Delete($temp)}
Write-Output "PASS $script:n readiness protocol checks; no native evidence generated"
