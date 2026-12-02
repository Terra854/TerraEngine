#requires -Version 7.4
# Offline validation only. No path is repinned or modified. The five known Pool
# import sidecars may refresh their source timestamp; authored JSON stays exact.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function GI-Need($ok,$reason){if(!$ok){throw $reason}}
function GI-Canonical($value){return & $script:GIFiles {param($v) ConvertTo-WaterProbeCanonicalValue $v | ConvertTo-Json -Depth 100 -Compress} $value}
function GI-Read($root,$rel){return & $script:GIFiles {param($r,$p) Read-WaterProbeJson (Join-Path $r $p)} $root $rel}
function GI-Pin($root,$rel){return & $script:GIFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $root $rel}
function Test-WaterControlGeneratedInputs {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][string]$OriginalProjectRoot,[Parameter(Mandatory)][string]$WaterToolRoot)
	$script:GIFiles=Import-Module (Resolve-Path -LiteralPath (Join-Path $WaterToolRoot 'WaterProbeFiles.psm1')).Path -PassThru
	$result=@{schemaVersion=1;fixtureId='water-control-generated-input-validation-v1';grade='Unverified';authoredInputsPreserved=$false;rawSourcesUnchanged=$false;rows=@();issues=@();scope='Only authored-input invariance and generated import serialization; no import request apply/residency/runtime proof'}
	$allowed=@('Assets/PoolMaterial0.tmat.meta','Assets/PoolMaterial1.tmat.meta','Assets/PoolMaterial2.tmat.meta','Assets/PoolMaterial3.tmat.meta','Assets/PoolUnitBox.obj.meta')
	$keys=@('compiledPath','guid','importerName','lastModified','settings','sourcePath')|Sort-Object
	$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	foreach($pin in $Plan.inputs){
		$row=@{path=$pin.path;before=$pin;after=$null;grade='Unverified';changedJsonPaths=@()}
		try{
			GI-Need ($seen.Add($pin.path)) 'Duplicate pinned input'
			$after=GI-Pin $Plan.project $pin.path;$row.after=$after;GI-Need ($null -ne $after) 'Pinned input missing'
			if($after.sha256 -ceq $pin.sha256 -and [string]$after.bytes -ceq [string]$pin.bytes){$row.grade='ByteExact'}
			else{
				GI-Need ($pin.path -cin $allowed -or $pin.path -ceq 'ProjectSettings/ProjectSettings.terra') 'Authored bytes changed outside exact generated allowlist'
				$original=GI-Pin $OriginalProjectRoot $pin.path;GI-Need ($null -ne $original -and $original.sha256 -ceq $pin.sha256 -and [string]$original.bytes -ceq [string]$pin.bytes) 'Original fixture bytes do not match initial copied pin'
				$a=GI-Read $OriginalProjectRoot $pin.path;$b=GI-Read $Plan.project $pin.path
				if($pin.path -ceq 'ProjectSettings/ProjectSettings.terra'){
					GI-Need ((GI-Canonical $a) -ceq (GI-Canonical $b)) 'ProjectSettings authored keys/values changed'
					$row.grade='ObservedJsonFormattingOnly';$row.changedJsonPaths=@()
				}else{
					GI-Need ($a -is [Collections.IDictionary] -and $b -is [Collections.IDictionary]) 'Metadata must be an object'
					GI-Need ((@($a.Keys|Sort-Object) -join ',') -ceq ($keys -join ',') -and (@($b.Keys|Sort-Object) -join ',') -ceq ($keys -join ',')) 'Metadata schema keys changed'
					GI-Need ($a.guid -is [string] -and $a.guid -cmatch '^[0-9a-f]{32}$' -and $a.guid -cne ('0'*32)) 'Original metadata UUID invalid'
					GI-Need ($a.lastModified -is [long] -or $a.lastModified -is [int]) 'Original timestamp nonintegral';GI-Need ($a.lastModified -eq 0) 'Only original uncooked timestamp0 fixture is qualified'
					GI-Need ($b.lastModified -is [long] -or $b.lastModified -is [int]) 'Generated timestamp nonintegral'
					$source=$pin.path.Substring(0,$pin.path.Length-5);$sourcePin=@($Plan.inputs|Where-Object path -CEQ $source);GI-Need ($sourcePin.Count -eq 1) 'Metadata source lacks exact original pin'
					$raw=GI-Pin $Plan.project $source;GI-Need ($raw.sha256 -ceq $sourcePin[0].sha256 -and [string]$raw.bytes -ceq [string]$sourcePin[0].bytes) 'Importer source bytes changed'
					GI-Need ($IsWindows) 'Exact Windows filesystem timestamp mapping unavailable'
					$ticks=(Get-Item -LiteralPath (Join-Path $Plan.project $source)).LastWriteTimeUtc.ToFileTimeUtc();GI-Need ($ticks -gt 0 -and $b.lastModified -eq $ticks) 'Generated timestamp differs from actual source FILETIME'
					$beforeAuthored=$a.Clone();$afterAuthored=$b.Clone();$beforeAuthored.Remove('lastModified');$afterAuthored.Remove('lastModified')
					GI-Need ((GI-Canonical $beforeAuthored) -ceq (GI-Canonical $afterAuthored)) 'UUID/importer/path/settings changed'
					GI-Need ($a.sourcePath -ceq [IO.Path]::GetFileName($source) -and $a.importerName -ceq $(if($source.EndsWith('.obj')){'MeshImporter'}else{'MaterialImporter'})) 'Original exact importer/source contract differs'
					$row.grade='ObservedGeneratedSourceTimestampAndFormatting';$row.changedJsonPaths=@('/lastModified');$row.source=$raw;$row.sourceFileTime=[string]$ticks;$row.assetId=$a.guid
				}
			}
		}catch{$row.reason=$_.Exception.Message;$result.issues+=,$pin.path+': '+$row.reason}
		$result.rows+=,$row
	}
	# Every original asset payload must itself be pinned and byte-exact, including
	# cases where an earlier semantic sidecar check failed. This diagnostic is not
	# skipped merely because a generated ProjectSettings serialization differed.
	$rawOk=$true
	foreach($source in @(Get-ChildItem -LiteralPath (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -In @('.obj','.tmat','.tewaterdepth'))){
		$rel='Assets/'+$source.Name;$pin=@($Plan.inputs|Where-Object path -CEQ $rel);$actual=GI-Pin $Plan.project $rel
		if($pin.Count -ne 1 -or $actual.sha256 -cne $pin[0].sha256 -or [string]$actual.bytes -cne [string]$pin[0].bytes){$rawOk=$false;$result.issues+='Raw source missing original exact pin or changed: '+$rel}
	}
	$result.rawSourcesUnchanged=$rawOk
	if(!$result.issues.Count -and $result.rows.Count -eq $Plan.inputs.Count -and $rawOk){$result.authoredInputsPreserved=$true;$result.grade='ObservedGeneratedPreparationInputInvariance'}
	return $result
}
Export-ModuleMember -Function Test-WaterControlGeneratedInputs
