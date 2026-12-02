#requires -Version 7.4
<# Coordinate the managed checkpoint of an owned normal editor or packaged game. #>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Lane,[Parameter(Mandatory)][string]$RunNonce,
 [Parameter(Mandatory)][ValidateSet('EditorGameView','ExportedRuntime')][string]$HostType,
 [ValidateRange(30,1800)][int]$TimeoutSeconds=300)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Lane);$path=Join-Path $root 'water-combined-observation.json'
$clock=[Diagnostics.Stopwatch]::StartNew();$boot=$null;$started=$false
while($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds){
	if(Test-Path -LiteralPath $path){
		try{
			$stream=[IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
			$reader=[IO.StreamReader]::new($stream);try{$row=$reader.ReadToEnd()|ConvertFrom-Json -AsHashtable}finally{$reader.Dispose()}
		}catch [IO.IOException]{Start-Sleep -Milliseconds 100;continue}
		if($row.fixtureId -cne 'water-combined-route-v1' -or $row.runNonce -cne $RunNonce -or $row.hostType -cne $HostType){throw 'Actual managed checkpoint identity differs'}
		if(!$boot){$boot=$row.bootId}elseif($boot -cne $row.bootId){throw 'Host restarted during lane'}
		if(!$started -and $row.phase -ceq 'Baseline'){
			$start=Join-Path $root 'water-combined-start.json';if(Test-Path $start){throw 'Start already exists; use a fresh lane'}
			[IO.File]::WriteAllText($start,(@{runNonce=$RunNonce;bootId=$boot}|ConvertTo-Json)+"`n")
			$started=$true
		}
		if($row.status -ceq 'Failed'){throw $row.failure}
		if($row.status -ceq 'Collected'){
			if(@($row.attempts).Count -ne 3){throw 'Expected exactly three scoped requests'}
			@{schemaVersion=1;fixtureId='water-combined-route-coordination-v1';runNonce=$RunNonce;bootId=$boot;hostType=$HostType;status='ManagedCollected';acceptanceGrade='Unverified';nativeProof='Inspect genuine independent native artifacts; never inferred from coordination';checkpoint='water-combined-observation.json'}|ConvertTo-Json
			return
		}
	}
	Start-Sleep -Milliseconds 100
}
throw 'Bounded checkpoint deadline expired; no native evidence was invented'
