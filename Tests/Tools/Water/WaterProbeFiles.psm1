#requires -Version 7.4
# Shared fixture paths, exact JSON snapshots and immutable artifact identities.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function ConvertTo-WaterProbeCanonicalValue($Value) {
	# Freeze authored source deterministically before hashing; independent runs
	# must not differ merely because a PowerShell hashtable changes key order.
	if($Value -is [Collections.IDictionary]){
		$keys=[string[]]$Value.Keys;[Array]::Sort($keys,[StringComparer]::Ordinal);$copy=[ordered]@{}
		foreach($key in $keys){$copy[$key]=ConvertTo-WaterProbeCanonicalValue $Value[$key]}
		return $copy
	}
	if($Value -is [Collections.IEnumerable] -and $Value -isnot [string]){
		$items=@();foreach($item in $Value){$items+=,(ConvertTo-WaterProbeCanonicalValue $item)};return ,$items
	}
	return $Value
}
function Write-WaterProbeJson([string]$Path,$Value) {
	$parent=Split-Path -Parent $Path;$null=[IO.Directory]::CreateDirectory($parent)
	$temp=$Path+'.pending-'+[guid]::NewGuid().ToString('N')
	try { [IO.File]::WriteAllText($temp,((ConvertTo-WaterProbeCanonicalValue $Value)|ConvertTo-Json -Depth 100),[Text.UTF8Encoding]::new($false));[IO.File]::Move($temp,$Path,$true) }
	finally {if([IO.File]::Exists($temp)){[IO.File]::Delete($temp)}}
}
function Read-WaterProbeJson([string]$Path) {
	# A producer can replace its completed publication atomically. Read one exact
	# snapshot, with duplicate properties rejected rather than silently overwritten.
	$stream=[IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete));$reader=[IO.StreamReader]::new($stream)
	try {$raw=$reader.ReadToEnd()}finally{$reader.Dispose()}
	$document=[Text.Json.JsonDocument]::Parse($raw)
	function CheckKeys($Element) {
		if($Element.ValueKind -eq [Text.Json.JsonValueKind]::Object){
			$keys=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
			foreach($p in $Element.EnumerateObject()){if(!$keys.Add($p.Name)){throw "Duplicate JSON property: $($p.Name)"};CheckKeys $p.Value}
		} elseif($Element.ValueKind -eq [Text.Json.JsonValueKind]::Array){foreach($v in $Element.EnumerateArray()){CheckKeys $v}}
	}
	try {CheckKeys $document.RootElement} finally {$document.Dispose()}
	return ConvertFrom-Json -InputObject $raw -AsHashtable -Depth 100
}
function Assert-WaterProbeNoReparseAncestor([string]$Path) {
	# Validate existing ancestors before creating or reading an owned directory.
	$current=[IO.Path]::GetFullPath($Path)
	while($current){
		if(Test-Path -LiteralPath $current){if((Get-Item -LiteralPath $current -Force).Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Reparse ancestor: $current"}}
		$parent=[IO.Path]::GetDirectoryName($current.TrimEnd('\','/'));if($parent -eq $current){break};$current=$parent
	}
}
function Get-WaterProbeArtifact([string]$Root,[string]$Relative) {
	# Check both lexical containment and each existing ancestor. Junctions and
	# symlinks cannot redirect a declared artifact outside this evidence owner.
	if([string]::IsNullOrWhiteSpace($Relative) -or $Relative.Contains('\') -or $Relative.Contains(':') -or [IO.Path]::IsPathRooted($Relative) -or @($Relative.Split('/')|Where-Object {$_ -in @('..','.','')}).Count){throw "Unsafe artifact path: $Relative"}
	Assert-WaterProbeNoReparseAncestor $Root
	$base=[IO.Path]::GetFullPath($Root).TrimEnd('\','/');$path=$base
	foreach($part in $Relative.Split('/')){
		$path=Join-Path $path $part
		if(Test-Path -LiteralPath $path){if((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Reparse artifact path: $Relative"}}
	}
	if(![IO.File]::Exists($path)){return $null}
	$item=Get-Item -LiteralPath $path
	return @{path=$Relative;sha256=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant();bytes=[string]$item.Length}
}
Export-ModuleMember -Function Assert-WaterProbeNoReparseAncestor,Write-WaterProbeJson,Read-WaterProbeJson,Get-WaterProbeArtifact
