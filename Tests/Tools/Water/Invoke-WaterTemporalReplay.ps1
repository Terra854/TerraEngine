#requires -Version 7.4
# Offline only. This entry never starts or focuses an application.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$CandidateLaneRoot,
	[Parameter(Mandatory)][string]$CurrentOnlyLaneRoot,[string]$SettledLaneRoot='',
	[uint64]$SettledMinimumWaterTick=0,
	[Parameter(Mandatory)][ValidateSet('Crest','Wake','Pour','Splash')][string]$EventKind,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$SourceId,
	[Parameter(Mandatory)][string]$OutputDirectory)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalReplay.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
$root=[IO.Path]::GetFullPath($OutputDirectory);Assert-WaterProbeNoReparseAncestor $root
if(Test-Path -LiteralPath $root){throw 'Fresh offline analysis output required'}
$argsCopy=@{EventKind=$EventKind;SourceId=$SourceId;ProbeFilesModule=(Join-Path $PSScriptRoot 'WaterProbeFiles.psm1')}
$candidate=Get-WaterTemporalLane @argsCopy -LaneRoot $CandidateLaneRoot -Role Candidate
$reference=Get-WaterTemporalLane @argsCopy -LaneRoot $CurrentOnlyLaneRoot -Role CurrentOnly
$settled=if($SettledLaneRoot){Get-WaterTemporalLane @argsCopy -LaneRoot $SettledLaneRoot -Role Settled}else{$null}
if($settled -and $SettledMinimumWaterTick){$settled.frames=@($settled.frames|Where-Object {[uint64]$_.scope.waterTick -ge $SettledMinimumWaterTick})}
$files=Join-Path $PSScriptRoot 'WaterProbeFiles.psm1'
$candidate=Add-WaterTemporalEventRegions $candidate $files
$reference=Add-WaterTemporalEventRegions $reference $files
if($settled){$settled=Add-WaterTemporalEventRegions $settled $files}
$score=Compare-WaterTemporalLanes $candidate $reference $settled
$recovery=Get-WaterTemporalRecoverySequences $candidate $reference $settled $files
Write-WaterProbeJson (Join-Path $root 'candidate.json') $candidate
Write-WaterProbeJson (Join-Path $root 'current-only.json') $reference
if($settled){Write-WaterProbeJson (Join-Path $root 'settled.json') $settled}
Write-WaterProbeJson (Join-Path $root 'sequence.json') $score
Write-WaterProbeJson (Join-Path $root 'recovery.json') $recovery
Write-Output (Join-Path $root 'sequence.json')
