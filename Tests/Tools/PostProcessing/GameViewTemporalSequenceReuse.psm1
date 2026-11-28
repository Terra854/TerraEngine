# This module performs file/provenance checks only. It never starts an editor,
# exporter or runtime. Invoke-GameViewTemporalSequence owns those processes.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function Get-SequencePayloadDigest([string]$Root,[string[]]$Paths,[string[]]$Extensions=@(),[switch]$NormalizeImportMetadata) {
	# Relative names participate in the digest: swapping two identical-length
	# payloads or removing a file must invalidate reuse just like changing bytes.
	$base=[IO.Path]::GetFullPath($Root);$rows=[Collections.Generic.List[object]]::new()
	foreach($relative in $Paths){
		$path=Join-Path $base $relative
		if(!(Test-Path -LiteralPath $path)){continue}
		$files=if(Test-Path -LiteralPath $path -PathType Leaf){@(Get-Item -LiteralPath $path)}else{@(Get-ChildItem -LiteralPath $path -File -Recurse)}
		foreach($file in $files){
			if($Extensions.Count -and $file.Extension.ToLowerInvariant() -cnotin $Extensions){continue}
			if(($file.Attributes -band [IO.FileAttributes]::ReparsePoint)-ne0){throw 'Reuse payload cannot contain symbolic file links.'}
			$relativePath=[IO.Path]::GetRelativePath($base,$file.FullName).Replace('\','/')
			if($NormalizeImportMetadata -and $file.Extension -ceq '.meta' -and $relativePath.StartsWith('Assets/',[StringComparison]::Ordinal)){
				# Startup refreshes import timestamps on cloned assets. The
				# script sidecar also describes whether its assembly was rebuilt.
				# Preserve identity, settings and other metadata in the digest.
				$metadata=Get-Content -LiteralPath $file.FullName -Raw|ConvertFrom-Json -AsHashtable
				$null=$metadata.Remove('lastModified')
				foreach($field in @('sourcePath','compiledPath')){
					if($metadata[$field] -is [string]){$metadata[$field]=$metadata[$field].Replace('\','/')}
				}
				if($relativePath -ceq 'Assets/Scripts/GameViewTemporalSequenceFixture.cs.meta' -and $metadata.settings){
					$null=$metadata.settings.Remove('lastBuildSummary')
				}
				$normalized=[Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $metadata -Compress -Depth 16))
				$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($normalized)).ToLowerInvariant()
				$rows.Add([ordered]@{path=$relativePath;length=$normalized.Length;sha256=$hash;normalization='exclude-import-bookkeeping'})
			}else{
				$rows.Add([ordered]@{path=$relativePath;length=$file.Length;sha256=(Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()})
			}
		}
	}
	$ordered=@($rows|Sort-Object -Property path -CaseSensitive)
	$bytes=[Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $ordered -Compress -Depth 8))
	return @{sha256=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant();fileCount=$ordered.Count;files=$ordered}
}
function Get-SequencePreparedDigest([string]$Project) {
	# Editor registration, logs, preferences and compiler scratch are mutable.
	# Authored sources, sidecar identities and cooked resources are stable.
	Get-SequencePayloadDigest $Project @('Assets','ProjectSettings','BuildProfiles','game.json','Assembly-CSharp.csproj','Build/Assets') -NormalizeImportMetadata
}
function Get-SequenceBuildDigest([string]$Install) {
	# Include native engine/plugin binaries, shader payloads and managed tooling,
	# not merely the launcher (which can remain identical between engine builds).
	Get-SequencePayloadDigest $Install @('Binaries','Editor','Engine','Launcher','Tests/Fixtures','Tests/Tools/Correctness/Fixtures/ManagedExportProject') @('.exe','.dll','.spv','.tspf','.json','.csproj','.cs','.hlsl','.tescene','.meta')
}
function Assert-SequenceDigest($Expected,$Actual,[string]$Label) {
	if($Expected.sha256 -cne $Actual.sha256 -or $Expected.fileCount -ne $Actual.fileCount){throw "$Label changed; use a new ReuseDirectory. Existing cache/evidence was preserved."}
}
Export-ModuleMember -Function Get-SequencePayloadDigest,Get-SequencePreparedDigest,Get-SequenceBuildDigest,Assert-SequenceDigest
