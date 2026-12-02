#requires -Version 7.4
# File-only observer for a parent-owned host. It never starts, stops or focuses
# an application, and creates no native evidence or masks of its own.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$LaneRoot,[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$RunNonce,
	[Parameter(Mandatory)][ValidateRange(0,100000)][uint64]$MinimumWaterTick,
	[Parameter(Mandatory)][ValidateRange(0,100000)][uint64]$MaximumWaterTick,
	[ValidateRange(1,64)][int]$CaptureCount=16,
	[ValidateRange(0,63)][int]$SettledCaptureCount=0,[uint64]$SettledMinimumWaterTick=0,[uint64]$SettledMaximumWaterTick=0,[ValidateRange(30,600)][int]$TimeoutSeconds=180,
	[switch]$Anchored,
	[ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType='ExportedRuntime')
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
$root=(Resolve-Path -LiteralPath $LaneRoot).Path;Assert-WaterProbeNoReparseAncestor $root
if($MaximumWaterTick -lt $MinimumWaterTick -or $MaximumWaterTick-$MinimumWaterTick -gt 4096){throw 'Bounded Water tick window required'}
if($CaptureCount+$SettledCaptureCount -gt 64){throw 'Native process permit budget is64'}
if($Anchored -and ($CaptureCount -ne 3 -or $SettledCaptureCount -ne 9)){throw 'Anchored capture needs exactly three recovery views and nine settled references'}
if($SettledCaptureCount -and ($SettledMinimumWaterTick -le $MaximumWaterTick -or $SettledMaximumWaterTick -lt $SettledMinimumWaterTick -or $SettledMaximumWaterTick-$SettledMinimumWaterTick -gt 4096)){throw 'Separate bounded late window required'}
# A permit has16 slots; the process has64. Only replace a permit after all
# its genuine completed colors have arrived, never from a timer alone.
$batches=@();$id=0
foreach($phase in @(@{name='Active';count=$CaptureCount;min=$MinimumWaterTick;max=$MaximumWaterTick},@{name='Settled';count=$SettledCaptureCount;min=$SettledMinimumWaterTick;max=$SettledMaximumWaterTick})){
	$remaining=$phase.count;while($remaining -gt 0){$id++;$take=[Math]::Min(16,$remaining);$batches+=,@{permitId=[string]$id;phase=$phase.name;count=$take;min=$phase.min;max=$phase.max};$remaining-=$take}
}
$batchIndex=0;$issued=@{};$total=$CaptureCount+$SettledCaptureCount
$path=Join-Path $root 'water-capture-permit.json';if(Test-Path $path){throw 'Capture permit already exists; use a fresh lane'}
Write-WaterProbeJson (Join-Path $root 'temporal-capture-watch-ready.json') @{schemaVersion=1;fixtureId='water-temporal-capture-watch-ready-v1';runNonce=$RunNonce;hostType=$HostType;scope='FileObserverOnly';scriptPath=$PSCommandPath}
$result=@{schemaVersion=1;fixtureId='water-temporal-capture-watch-v1';runNonce=$RunNonce;hostType=$HostType;grade='Unverified';armed=$false;permits=@();phases=$batches;accepted=@();completed=@();missing=@()}
$acceptedAnchors=@{};$completedAnchors=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$clock=[Diagnostics.Stopwatch]::StartNew();$stream=$null;$owner=$null;$scope=$null;$pending='';$armed=$false
$buffer=[byte[]]::new(65536);$chars=[char[]]::new(65536);$decoder=[Text.Encoding]::UTF8.GetDecoder()
try {
	while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds){
		if(!$owner -and (Test-Path (Join-Path $root 'owned-host-start.json'))){
			$identity=Read-WaterProbeJson (Join-Path $root 'owned-host-start.json')
			if($identity.runNonce -cne $RunNonce -or $identity.hostType -cne $HostType){throw 'Owned native host identity differs'}
			$owner=Get-Process -Id $identity.processId -ErrorAction SilentlyContinue
		}
		if(!$stream -and (Test-Path (Join-Path $root 'stderr.log'))){$stream=[IO.FileStream]::new((Join-Path $root 'stderr.log'),'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))}
		if($stream){
			while(($bytes=$stream.Read($buffer,0,$buffer.Length)) -gt 0){
				$count=$decoder.GetChars($buffer,0,$bytes,$chars,0,$false);$pending+=[string]::new($chars,0,$count)
				while(($end=$pending.IndexOf("`n",[StringComparison]::Ordinal)) -ge 0){
					$line=$pending.Substring(0,$end).TrimEnd("`r");$pending=$pending.Substring($end+1)
					if(!$line.StartsWith('WATER_NATIVE {',[StringComparison]::Ordinal)){continue}
					if($line -notmatch '"kind"\s*:\s*"(?:water-output-completed|water-capture-permit-accepted|water-temporal-boundary-pair-completed|view-admitted)"'){continue}
					$row=ConvertFrom-Json -InputObject $line.Substring(13) -AsHashtable -Depth 100
					if($row.kind -ceq 'water-output-completed' -and $row.Contains('captureProof') -and $row.captureProof -and $row.captureProof.scope){
						$scope=$row.captureProof.scope
						if(!$Anchored -and $row.capturePermit -and $row.capturePermit.runNonce -ceq $RunNonce -and $issued.ContainsKey([string]$row.capturePermit.permitId)){$result.completed+=,$row}
					}
					if($row.kind -ceq 'water-capture-permit-accepted' -and $row.runNonce -ceq $RunNonce -and $issued.ContainsKey([string]$row.permitId)){
						if(!$Anchored){$result.accepted+=,$row}
						elseif($row.Contains('anchored') -and $row.anchored -and $row.accepted){
							$key=[string]$row.permitId+':'+[string]$row.ordinal
							if($acceptedAnchors.ContainsKey($key)){throw 'Duplicate accepted anchored HDR permit ordinal'}
							$acceptedAnchors[$key]=$row;$result.accepted+=,$row
						}
					}
					if($Anchored -and $row.kind -ceq 'water-temporal-boundary-pair-completed' -and
						$row.Contains('anchoredCoverage') -and $row.Contains('capturePermit')){
						$permit=$row.capturePermit;$key=[string]$permit.permitId+':'+[string]$permit.ordinal
						if($permit.runNonce -cne $RunNonce -or !$issued.ContainsKey([string]$permit.permitId)){continue}
						$accepted=$acceptedAnchors[$key]
						if(!$accepted -or !$permit.queueAccepted -or [string]$accepted.scope.frame -cne [string]$row.frame -or
							[uint64]$row.coveringFenceEpoch -eq 0 -or [uint64]$row.submissionSerial -eq 0){throw 'Anchored HDR completion lacks its exact accepted command'}
						if(!$completedAnchors.Add($key)){throw 'Duplicate completed anchored HDR permit ordinal'}
						$result.completed+=,$row
					}
					if($armed){$b=$batches[$batchIndex];$done=@($result.completed|Where-Object {[string]$_.capturePermit.permitId -ceq $b.permitId}).Count;if($done -eq $b.count){$batchIndex++;$armed=$false}}
					if($batchIndex -lt $batches.Count){$b=$batches[$batchIndex]}
					if(!$armed -and $batchIndex -lt $batches.Count -and $scope -and $row.kind -ceq 'view-admitted' -and [uint64]$row.waterTick+16 -ge $b.min){
						$expectedKind=if($HostType -ceq 'ExportedRuntime'){2}else{0}
						if([int]$scope.outputKind -ne $expectedKind -or [int]$row.outputKind -ne $expectedKind -or [string]$scope.renderer -cne [string]$row.renderer -or [string]$scope.backend -cne [string]$row.backend -or [string]$scope.waterEpoch -cne [string]$row.waterEpoch -or [string]$scope.referenceViewId -cne [string]$row.view -or [string]$scope.settingsRevision -cne [string]$row.settingsRevision){continue}
						if([uint64]$row.waterTick -gt $b.max){throw 'Exact capture window already passed; not retimed'}
						$permit=@{schemaVersion=1;fixtureId='water-frame-capture-permit-v1';runNonce=$RunNonce;permitId=$b.permitId;minimumFrame=[string]([uint64]$row.frame+1);maximumFrame=[string]([uint64]$row.frame+4096);minimumWaterTick=[string]$b.min;maximumWaterTick=[string]$b.max;captureCount=[string]$b.count}
						foreach($key in @('project','play','renderer','backend','scene','cameraId','objectGeneration','componentGeneration','bindingGeneration','viewType','outputKind','outputId','viewLifetime','referenceViewId','waterEpoch')){$permit[$key]=[string]$scope[$key]}
						# Deliberately no currentWakeSourceId guard: prior-only and retired
						# event frames must remain eligible for the genuine local test.
						Write-WaterProbeJson $path $permit;$result.permits+=,$permit;$issued[$b.permitId]=$true;$result.armed=$true;$armed=$true
					}
				}
				if($pending.Length -gt 8388608){throw 'Oversized/unterminated native trace row'}
			}
		}
		if($result.completed.Count -eq $total){$result.grade='ObservedCompletedCaptureReceiptsOnly';break}
		if($owner -and $owner.HasExited){$result.missing+='Owned host exited before every requested completed image; no missing receipt inferred';break}
		Start-Sleep -Milliseconds 75
	}
	if($result.completed.Count -ne $total){$result.missing+='Incomplete exact capture window; event matching/local masks/pixels still require offline analysis'}
} catch {$result.missing+=,$_.Exception.Message}
finally {if($stream){$stream.Dispose()};if($owner){$owner.Dispose()};Write-WaterProbeJson (Join-Path $root 'temporal-capture-watch.json') $result}
$result
