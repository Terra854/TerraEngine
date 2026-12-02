# Pin scene membership and the installed, predeclared selected case table.
# This only writes validation inputs before an owned host starts. It does not
# grant native execution, physical VRS or completion proof to any requested row.
function Initialize-WaterFineScope($Recipe, $Lane, [string]$Directory) {
	$scene = Get-Content -LiteralPath $Recipe.scene -Raw | ConvertFrom-Json -AsHashtable
	$water = @($scene.objects | Where-Object { $_.components.Contains('WaterBodyComponent') })
	$meshes = @($scene.objects | Where-Object { $_.components.Contains('MeshRenderComponent') })
	$expectedOpaque = @(1..4 | ForEach-Object { 'bc00000000000000000000000000000' + $_ })
	if ($water.Count -ne 1 -or $water[0].uuid -cne 'be000000000000000000000000000001' -or $meshes.Count -ne 4 -or
		@($meshes | Where-Object { $_.uuid -cnotin $expectedOpaque }).Count -or @($meshes.uuid | Sort-Object -Unique).Count -ne 4) {
		throw 'The original combined Water fixture membership changed.'
	}
	if ($Lane.hostType -cnotin @('EditorGameView','ExportedRuntime')) { throw 'Unknown fine-scope host.' }
	$fixture = if ($Recipe.Contains('fixture')) { $Recipe.fixture } else {
		# The original three-row caller supplies its installed editor path.
		Join-Path (Split-Path (Split-Path $Recipe.editor.executable -Parent) -Parent) 'Tests/Fixtures/Water/Graphics'
	}
	$matrixPath = Join-Path $fixture 'camera-matrix.json'
	$matrix = Get-Content -LiteralPath $matrixPath -Raw | ConvertFrom-Json -AsHashtable
	if ($matrix.schemaVersion -ne 1 -or $matrix.fixtureId -cne 'water-graphics-camera-matrix-v1' -or $matrix.rows.Count -ne 48) {
		throw 'Installed Water camera matrix changed.'
	}
	$hostRows = @($matrix.rows | Where-Object { $_.host -ceq $Lane.hostType })
	if ($hostRows.Count -ne 24) { throw 'Installed matrix lacks exactly24 host rows.' }
	$manifestName = 'host-manifest.json'; $manifestPath = Join-Path $Directory $manifestName
	if (Test-Path -LiteralPath $manifestPath) {
		$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json -AsHashtable
		if ($manifest.schemaVersion -ne 1 -or $manifest.runNonce -cne $Recipe.runNonce -or $manifest.hostType -cne $Lane.hostType) { throw 'Selected host manifest belongs to another run.' }
	} else {
		if (!$Recipe.Contains('fixtureId') -or $Recipe.fixtureId -cne 'water-combined-route-v1') { throw 'Matrix selection has no pinned host manifest.' }
		# Compatibility is restricted to the existing installed three-row fixture,
		# not inferred from a later checkpoint or a matching rate-on suffix.
		$legacyIds = @('native-off-rate-off','temporal-msaa4-rate-off','temporal-msaa4-rate-on')
		$manifest = [ordered]@{schemaVersion=1;runNonce=$Recipe.runNonce;hostType=$Lane.hostType;cases=@($hostRows | Where-Object { $_.caseId -cin $legacyIds })}
		if ($manifest.cases.Count -ne 3) { throw 'Installed legacy case table changed.' }
		$manifestName = 'water-fine-selected-manifest.json'; $manifestPath = Join-Path $Directory $manifestName
		[IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json -Depth 30), [Text.UTF8Encoding]::new($false))
	}
	if (!$manifest.cases.Count -or $manifest.cases.Count -gt 24) { throw 'Selected case capacity exceeded.' }
	$ids = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal); $cases = @()
	foreach ($selected in $manifest.cases) {
		if (!$ids.Add([string]$selected.caseId)) { throw 'Duplicate selected case.' }
		$matches = @($hostRows | Where-Object { $_.caseId -ceq $selected.caseId })
		if ($matches.Count -ne 1) { throw 'Selection is not one installed predeclared case.' }
		$row = $matches[0]
		foreach ($key in @('aaMode','upscalingMode','vrsEnabled','internalScale','sharpness')) {
			if ($row.requested[$key] -ne $selected.requested[$key] -or $null -eq $selected.requested[$key]) { throw "Selected tuple differs from installed case: $key" }
		}
		if ($row.cameraObjectId -cne 'bd000000000000000000000000000001' -or $row.waterObjectId -cne $water[0].uuid -or
			$row.sampleCount -ne $(if ($row.requested.aaMode -eq 4) {4} else {1}) -or ($row.outputExtent -join ',') -cne '640,360') { throw 'Installed geometry/extent/sample contract changed.' }
		$cases += [ordered]@{caseId=$row.caseId;requested=$row.requested;sampleCount=$row.sampleCount;internalExtent=$row.internalExtent;outputExtent=$row.outputExtent}
	}
	$table = [ordered]@{schemaVersion=1;fixtureId='water-fine-selected-cases-v1';runNonce=$Recipe.runNonce;hostType=$Lane.hostType;installedMatrixSha256=(Get-FileHash -LiteralPath $matrixPath -Algorithm SHA256).Hash.ToLowerInvariant();cases=$cases}
	$tablePath = Join-Path $Directory 'water-fine-case-table.json'
	[IO.File]::WriteAllText($tablePath, ($table | ConvertTo-Json -Depth 12), [Text.UTF8Encoding]::new($false))
	$adapter = if ($Recipe.Contains('adapterUuid')) { $Recipe.adapterUuid } else { $Lane.environment.TERRAENGINE_WATER_VULKAN_UUID }
	if ([string]$adapter -cnotmatch '^[0-9a-f]{32}$') { throw 'Fine scope requires the exact admitted device UUID.' }
	$pin = [ordered]@{
		schemaVersion = 2; runNonce = $Recipe.runNonce; hostType = $Lane.hostType; adapterUuid = $adapter
		sceneSha256 = (Get-FileHash -LiteralPath $Recipe.scene -Algorithm SHA256).Hash.ToLowerInvariant()
		waterObjectId = $water[0].uuid; opaqueObjects = @($meshes | ForEach-Object uuid)
		caseTableSha256 = (Get-FileHash -LiteralPath $tablePath -Algorithm SHA256).Hash.ToLowerInvariant()
		hostManifestName = $manifestName; hostManifestSha256 = (Get-FileHash -LiteralPath $manifestPath -Algorithm SHA256).Hash.ToLowerInvariant()
	}
	$file = Join-Path $Directory 'water-fine-scope.json'
	[IO.File]::WriteAllText($file, ($pin | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
	return (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
}
