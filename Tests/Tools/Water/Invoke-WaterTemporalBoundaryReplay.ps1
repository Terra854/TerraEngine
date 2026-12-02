#requires -Version 7.4
# Offline only. Native same-command HDR and masks must already exist.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$LaneRoot,[Parameter(Mandatory)][ValidateSet('Wake','Splash','Pour')][string]$EventKind,
	[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$SourceId,
	[Parameter(Mandatory)][uint64]$SettledMinimumWaterTick,[Parameter(Mandatory)][string]$OutputDirectory,[string]$AnalyzedLanePath='',[ValidateSet(1,3)][int]$SettledReplicatesPerPhase=1)
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterProbeFiles.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalReplay.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalBoundaryEvidence.psm1') -Force
$root=[IO.Path]::GetFullPath($OutputDirectory);Assert-WaterProbeNoReparseAncestor $root;if(Test-Path $root){throw 'Fresh offline evidence directory required'}
$files=Join-Path $PSScriptRoot 'WaterProbeFiles.psm1'
if($AnalyzedLanePath){$lane=Read-WaterProbeJson $AnalyzedLanePath;if($lane.root -ine (Resolve-Path $LaneRoot).Path -or $lane.eventKind -cne $EventKind -or $lane.sourceId -cne $SourceId){throw 'Previously analyzed lane owner differs'}}else{$lane=Get-WaterTemporalLane -LaneRoot $LaneRoot -EventKind $EventKind -SourceId $SourceId -ProbeFilesModule $files;$lane=Add-WaterTemporalEventRegions $lane $files}
$evidence=Get-WaterTemporalBoundaryEvidence $lane $files;$recovery=Measure-WaterTemporalBoundaryRecovery $evidence $SettledMinimumWaterTick $files -SettledReplicatesPerPhase $SettledReplicatesPerPhase
$compact=@{schemaVersion=1;fixtureId=$evidence.fixtureId;grade=$evidence.grade;eventKind=$EventKind;sourceId=$SourceId;root=$evidence.root;positiveVacatedEvents=$evidence.positiveVacatedEvents;rejected=$evidence.rejected;missing=$evidence.missing;frames=@()}
foreach($f in $evidence.frames){$compact.frames+=,@{grade=$f.grade;boundary=$f.boundary;normal=$f.normal;currentOnly=$f.currentOnly;normalAcceptedHistory=$f.normalAcceptedHistory;perPixelHistoryValidity=$f.perPixelHistoryValidity;byteIdentical=$f.byteIdentical;nativeScope=$f.nativeFrame.scope;eventRegionCount=$f.regions.Count;vacated=$f.vacated}}
Write-WaterProbeJson (Join-Path $root 'boundary-pairs.json') $compact
Write-WaterProbeJson (Join-Path $root 'boundary-recovery.json') $recovery
Write-Output (Join-Path $root 'boundary-recovery.json')
