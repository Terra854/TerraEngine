#requires -Version 7.4
# Installed owner-retirement replay for the original slow-dive scene. The host
# owns candidate identity and guard results. This controller binds an immutable
# arm to an accepted provider receipt and drives only its disposable editor.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-InteractionRetirementSeed([string]$Log, [string]$ActorId, [string]$BodyId,
	[hashtable]$Replacement = @{}) {
	if (!(Test-Path -LiteralPath $Log -PathType Leaf)) { return }
	# The log is written live. An incomplete tail can be retried without
	# accepting an unparseable owner or consulting a different process.
	foreach ($line in (Get-Content -LiteralPath $Log -Tail 200)) {
		if (!$line.StartsWith('WATER_NATIVE ', [StringComparison]::Ordinal) -or
			!$line.Contains('"water-runtime-cpu-owners"')) { continue }
		try { $row = ConvertFrom-Json $line.Substring(13) -AsHashtable -Depth 100 }
		catch { continue }
		if ($row['proofScope'] -cne 'AcceptedProtectedCpuPublication' -or !$row['actors'] -or
			!$row['actors']['completedProvider']) { continue }
		if ($Replacement['retiredScene'] -and $row.sceneGeneration -ceq $Replacement['retiredScene']) { continue }
		$actor = @($row.actors.admissions | Where-Object {
			$contact = !$Replacement['contactDisabled']
			$_.identity.objectId -ceq $ActorId -and $_.reason -ceq 'Ready' -and
				$_.contactIntent -eq $contact -and $_.forceIntent
		})
		$body = @($row.bodies | Where-Object { $_.identity.objectId -ceq $BodyId })
		if ($actor.Count -ne 1 -or $body.Count -ne 1) { continue }
		if ($Replacement['world'] -and $actor[0].providerCapture.world.generation -cne $Replacement['world']) { continue }
		if ($Replacement['sourceLifetime'] -and $actor[0].identity.objectGeneration -cne $Replacement['sourceLifetime']) { continue }
		if ($Replacement['sourceComponent'] -and $actor[0].identity.interactionGeneration -cne $Replacement['sourceComponent']) { continue }
		if ($Replacement['waterComponent'] -and $body[0].componentGeneration -cne $Replacement['waterComponent']) { continue }
		$steps = @($row.actors.completedProvider.steps | Where-Object {
			$_.participants.actor.objectId -ccontains $ActorId
		})
		if (!$steps.Count) { continue }
		$step = $steps[-1]
		return @{row=$row;actor=$actor[0];body=$body[0];providerTick=[UInt64]$step.token.providerTick}
	}
}

function Test-InteractionRetirementReceipt($Arm, $Held, $Terminal) {
	# Grade the observed mutation and owner identities. A native status string
	# alone cannot qualify an installed case.
	if ($Held.schema -cne 'water-interaction-retirement-held-v1' -or
		[UInt64]$Held.actualProviderSteps -eq 0 -or !@($Held.providerProofs).Count -or
		[UInt64]$Held.inputGeneration -eq 0 -or $Held.candidateSurface -eq '0') {
		return 'The candidate has no actual completed provider work.'
	}
	$before = $Held.before
	$replacement = $Terminal.replacement
	if ($before.source.objectId -cne $Arm.sourceObjectId -or
		$before.source.sceneGeneration -cne $Arm.expectedSceneGeneration -or
		$before.source.objectGeneration -cne $Arm.expectedSourceObjectGeneration -or
		$before.source.componentGeneration -cne $Arm.expectedSourceComponentGeneration -or
		$before.water.objectId -cne $Arm.waterObjectId -or
		$before.water.objectGeneration -cne $Arm.expectedWaterObjectGeneration -or
		$before.water.componentGeneration -cne $Arm.expectedWaterComponentGeneration -or
		$before.water.transformRevision -cne $Arm.expectedWaterTransformRevision -or
		$Held.guard.waterEpoch -cne $Arm.expectedWaterEpoch) {
		return 'The completed candidate does not match the armed source and Water generations.'
	}
	if ($Terminal.publication.originalCandidateAdopted -ne $false -or
		$Terminal.publication.actualSurface -ceq $Held.candidateSurface) {
		return 'The original candidate remained visible after its owner changed.'
	}
	if ($Arm.caseId -ceq 'retire-scene') {
		if ($Terminal.outcome -cnotin @('ProtectedStaleInputRejection','DiscardedByShutdown') -or
			$replacement.source.sceneGeneration -ceq $Arm.expectedSceneGeneration) {
			return 'The actual scene lifetime did not retire the candidate.'
		}
		return
	}
	if (!$Terminal.mutation.committed -or !$Terminal.publication.surfaceUnchanged -or
		!$Terminal.publication.actorsUnchanged -or $Terminal.publication.actualSurface -cne $Held.beforeSurface -or
		$Terminal.publication.actualActors -cne $Held.beforeActors) {
		return 'The mutation did not commit with the prior coherent publication intact.'
	}
	if ($Terminal.outcome -cnotin @('ProtectedStaleInputRejection','ProviderOutputDiscarded')) {
		return 'The protected boundary did not report a stale result or a real provider discard.'
	}
	if ($Arm.caseId -cne 'retire-provider' -and
		(!$Terminal.unaffectedActorsUnchanged -or !@($Terminal.unaffectedActorsBefore).Count)) {
		return 'The witness did not retain the independent original dry actor.'
	}
	switch ($Arm.caseId) {
		'retire-interactor' {
			if (!$Terminal.mutation.inverseApplied -or !$replacement.source.present -or
				$replacement.source.objectId -cne $before.source.objectId -or
				$replacement.source.objectGeneration -ceq $before.source.objectGeneration -or
				$replacement.source.componentGeneration -ceq $before.source.componentGeneration) {
				return 'The original UUID did not return with new object and interaction generations.'
			}
		}
		'retire-water' {
			if (!$Terminal.mutation.inverseApplied -or !$replacement.water.present -or
				!$replacement.water.hasWaterComponent -or
				$replacement.water.objectId -cne $before.water.objectId -or
				$replacement.water.componentGeneration -ceq $before.water.componentGeneration) {
				return 'The original Water component did not return under a new generation.'
			}
		}
		'retire-provider' {
			if ($replacement.world.generation -ceq $before.world.generation -or
				$Terminal.publication.originalWorkerOutputStillCurrent) {
				return 'The provider restart retained the original world or worker output.'
			}
		}
		'disable-contact' {
			if (!$before.source.surfaceContactEnabled -or $replacement.source.surfaceContactEnabled -or
				!$before.source.physicsForcesEnabled -or !$replacement.source.physicsForcesEnabled) {
				return 'The contact-only change did not retain the independent force setting.'
			}
		}
		'teleport-reset' {
			if ($replacement.source.transformRevision -ceq $before.source.transformRevision) {
				return 'The authored discontinuity did not advance the source transform revision.'
			}
		}
	}
}

function Invoke-WaterInteractionRetirementReplay {
	[CmdletBinding()]
	param(
		[Parameter(Mandatory)][string]$InstallRoot,
		[Parameter(Mandatory)][string]$FixtureRoot,
		[Parameter(Mandatory)][string]$WaterToolRoot,
		[Parameter(Mandatory)][string]$OutputDirectory,
		[Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{32}$')][string]$AdapterUuid,
		[ValidateRange(1024,65533)][int]$Port = 43279,
		[ValidateSet('retire-interactor','retire-water','retire-scene','retire-provider','disable-contact','teleport-reset')]
		[string[]]$CaseId = @('retire-interactor','retire-water','retire-scene','retire-provider','disable-contact','teleport-reset')
	)
	if (!$IsWindows -or $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -cne '1') { throw 'Windows Testing native probe required.' }
	Import-Module (Join-Path $WaterToolRoot 'WaterProbeFiles.psm1') -Force
	Import-Module (Join-Path $WaterToolRoot 'WaterProbeHosts.psm1') -Force
	$pool = Import-Module (Join-Path $WaterToolRoot 'WaterPoolReplay.psm1') -Force -PassThru
	$install = (Resolve-Path -LiteralPath $InstallRoot).Path
	$fixture = (Resolve-Path -LiteralPath $FixtureRoot).Path
	$root = [IO.Path]::GetFullPath($OutputDirectory)
	foreach ($path in @($install,$fixture,$root)) { Assert-WaterProbeNoReparseAncestor $path }
	if (Test-Path -LiteralPath $root) { throw 'The retirement replay requires a fresh evidence root.' }
	foreach ($parent in @($install,$fixture)) {
		$prefix = $parent.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar
		if ($root.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) {
			throw 'The retirement evidence root must be outside the install and fixtures.'
		}
	}
	$null = [IO.Directory]::CreateDirectory($root)
	$scene = 'Assets/Scenes/dive-force-release-slow.tescene'
	$controlScene = 'Assets/Scenes/continuous-contact.tescene'
	$actorId = 'e3000000000000000000000000000002'
	$bodyId = 'e3000000000000000000000000000001'
	$recipe = Read-WaterProbeJson (Join-Path $fixture 'retirement-recipe.json')
	$inventory = Read-WaterProbeJson (Join-Path $fixture 'source-files.json')
	$authoredInputs = Read-WaterProbeJson (Join-Path $fixture 'input-manifest.json')
	$fixturePins = @('retirement-recipe.json', "project/$scene", "project/$controlScene")
	foreach ($name in $fixturePins) {
		$entries = if ($name.StartsWith('project/')) { $authoredInputs.files } else { $inventory.files }
		$pin = @($entries | Where-Object path -CEQ $name)
		$actual = Get-WaterProbeArtifact $fixture $name
		if ($pin.Count -ne 1 -or !$actual -or $pin[0].sha256 -cne $actual.sha256) {
			throw "Retirement source drifted from its fixture inventory. $name"
		}
	}
	$summary = @{
		schemaVersion=1; status='Unverified'; scope='InstalledProtectedWaterInteractionRetirement'
		fixture=@($fixturePins | ForEach-Object { Get-WaterProbeArtifact $fixture $_ })
		installed=@('Editor/TerraEngine-Editor.exe','Engine/TerraEngine.dll' |
			ForEach-Object { Get-WaterProbeArtifact $install $_ })
		cases=@()
	}
	foreach ($id in ($CaseId | Select-Object -Unique)) {
		if (@($recipe.cases | Where-Object id -CEQ $id).Count -ne 1) { throw "Original case missing. $id" }
		$record = @{caseId=$id; status='Unverified'}
		$summary.cases += ,$record
		$lane = Join-Path $root $id
		$protocol = Join-Path $lane 'protocol'
		$project = Join-Path $lane 'project'
		$processDir = Join-Path $lane 'process'
		$rpcLog = Join-Path $lane 'rpc.jsonl'
		$null = [IO.Directory]::CreateDirectory($protocol)
		$owner = $null
		$playing = $false
		$rpc = $null
		try {
			if (Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue) {
				throw 'The owned retirement MCP port is in use.'
			}
			Copy-Item -LiteralPath (Join-Path $fixture 'project') -Destination $project -Recurse
			Copy-Item -LiteralPath (Join-Path $install 'Editor/Project/Templates/UserSettings') -Destination $project -Recurse
			$prefs = Join-Path $lane 'preferences.json'
			Write-WaterProbeJson $prefs @{
				recentProjects=@(); autoBuildScripts=$false; editorMcpEnabled=$true;
				editorMcpWriteModeDefault='writes_enabled'; editorMcpListenPort=$Port;
				rendererDiagnosticsPreferencesInitialized=$true; vulkanValidationLayers=$false; renderDebugDiagnostics=$true
			}
			$nonce = [guid]::NewGuid().ToString('N')
			$request = [guid]::NewGuid().ToString('N')
			$environment = @{
				TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1'; TERRAENGINE_WATER_VULKAN_UUID=$AdapterUuid;
				TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'; TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;
				TERRAENGINE_WATER_RETIREMENT_ROOT=$protocol; TERRAENGINE_WATER_RETIREMENT_RUN_NONCE=$nonce;
				TERRAENGINE_WATER_OUTPUT_ROOT=$protocol
			}
			$owner = Start-WaterHost (Join-Path $install 'Editor/TerraEngine-Editor.exe') @('--project',$project) $processDir $environment
			$record.processId = $owner.process.Id
			$record.runNonce = $nonce
			$record.requestId = $request
			$rpc = {
				param($operation,$arguments=@{})
				$listener = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
				if ($listener.Count -ne 1 -or $listener[0].OwningProcess -ne $owner.process.Id) {
					throw 'The retirement controller lost its owned editor listener.'
				}
				& $pool { param($p,$n,$a,$l) Invoke-WaterPoolTool $p $n $a $l } $Port $operation $arguments $rpcLog
			}
			$wait = {
				param($description,$check,$seconds=35)
				& $pool { param($o,$d,$c,$t) Wait-WaterPoolCondition $o.process $d $c $t } $owner $description $check $seconds
			}
			$null = & $wait 'owned retirement project' {
				$listener = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
				if ($listener.Count -ne 1 -or $listener[0].OwningProcess -ne $owner.process.Id) { return }
				$state = (& $rpc 'project.state').data
				if ($state.projectRoot -ieq $project -and !$state.assetImportsActive) { $state }
			} 90
			$null = & $rpc 'scene.open' @{path=$scene}
			$null = & $rpc 'play.enter' @{expectedState='stopped'}
			$playing = $true
			$seed = & $wait 'accepted original actor/body bindings' {
				Get-InteractionRetirementSeed (Join-Path $processDir 'stderr.log') $actorId $bodyId
			}
			Write-WaterProbeJson (Join-Path $lane 'seed.json') $seed.row
			$external = $id -ceq 'retire-scene'
			$arm = @{
				schema='water-interaction-retirement-arm-v1'; runNonce=$nonce; requestId=$request; caseId=$id
				mode=if ($external) { 'ExternalHold' } else { 'NativeInline' }
				sourceObjectId=$actorId; waterObjectId=$bodyId
				expectedSceneGeneration=[string]$seed.row.sceneGeneration
				expectedWaterEpoch=[string]$seed.row.waterTime.epoch
				expectedSourceObjectGeneration=[string]$seed.actor.identity.objectGeneration
				expectedSourceComponentGeneration=[string]$seed.actor.identity.interactionGeneration
				expectedWaterObjectGeneration=[string]$seed.body.identity.objectGeneration
				expectedWaterComponentGeneration=[string]$seed.body.componentGeneration
				expectedWaterTransformRevision=[string]$seed.body.transformRevision
				minimumProviderTick=[string]($seed.providerTick + 1)
			}
			$release = @{
				schema='water-interaction-retirement-release-v1'; runNonce=$nonce; requestId=$request; caseId=$id
				candidateId='first-matching-generation'
			}
			if (!$external) { Write-WaterProbeJson (Join-Path $protocol 'release.json') $release }
			Write-WaterProbeJson (Join-Path $protocol 'arm.json') $arm
			$held = & $wait 'retained exact Water candidate' {
				$file = Join-Path $protocol 'held.json'
				if (Test-Path -LiteralPath $file) { Read-WaterProbeJson $file }
			}
			if ($held.runNonce -cne $nonce -or $held.requestId -cne $request -or $held.caseId -cne $id -or
				[string]::IsNullOrWhiteSpace($held.candidateId)) { throw 'The held receipt has the wrong owner.' }
			if ($external) {
				# Ordinary play exit restores a new scene lifetime. Open a second
				# original document, then reopen the initial bytes through MCP.
				$record.playExit = (& $rpc 'play.exit').data
				$playing = $false
				$record.alternateScene = (& $rpc 'scene.open' @{path=$controlScene}).data
				$record.reopenedScene = (& $rpc 'scene.open' @{path=$scene}).data
				$release.candidateId = $held.candidateId
				Write-WaterProbeJson (Join-Path $protocol 'release.json') $release
			}
			$terminal = & $wait 'terminal retirement observation' {
				$file = Join-Path $protocol 'receipt.json'
				if (Test-Path -LiteralPath $file) { Read-WaterProbeJson $file }
			}
			if ($terminal.schema -cne 'water-interaction-retirement-receipt-v1' -or
				$terminal.runNonce -cne $nonce -or $terminal.requestId -cne $request -or
				$terminal.caseId -cne $id -or $terminal.candidateId -cne $held.candidateId) {
				throw 'The terminal result does not own the exact held candidate.'
			}
			$record.status = 'ObservedTerminalReceipt'
			$record.receipt = Get-WaterProbeArtifact $root "$id/protocol/receipt.json"
			$record.held = Get-WaterProbeArtifact $root "$id/protocol/held.json"
			$record.seed = Get-WaterProbeArtifact $root "$id/seed.json"
			$record.output = $terminal
			$failure = Test-InteractionRetirementReceipt $arm $held $terminal
			if ($failure) {
				$record.failure = $failure
				if ($terminal.status -ceq 'Failed') { $record.status = 'Failed' }
			} else {
				$record.status = 'ObservedProtectedOwnerRetirement'
			}
			if ($record.status -ceq 'ObservedProtectedOwnerRetirement' -and
				$id -cne 'teleport-reset') {
				# Require a new actual provider step with the replacement
				# authority. The retained pre-mutation receipt cannot qualify.
				$bindings = @{}
				if ($external) {
					$null = & $rpc 'play.enter' @{expectedState='stopped'}
					$playing = $true
					$bindings.retiredScene = $arm.expectedSceneGeneration
				} elseif ($id -ceq 'retire-provider') {
					$bindings.world = $terminal.replacement.world.generation
				} elseif ($id -ceq 'retire-interactor') {
					$bindings.sourceLifetime = $terminal.replacement.source.objectGeneration
					$bindings.sourceComponent = $terminal.replacement.source.componentGeneration
				} elseif ($id -ceq 'retire-water') {
					$bindings.waterComponent = $terminal.replacement.water.componentGeneration
				} elseif ($id -ceq 'disable-contact') {
					$bindings.contactDisabled = $true
				}
				$record.status = 'ObservedTerminalReceipt'
				$replacement = & $wait 'completed replacement provider binding' {
					Get-InteractionRetirementSeed (Join-Path $processDir 'stderr.log') $actorId $bodyId $bindings
				}
				Write-WaterProbeJson (Join-Path $lane 'replacement-provider.json') $replacement.row
				$record.replacement = Get-WaterProbeArtifact $root "$id/replacement-provider.json"
				$record.status = 'ObservedProtectedOwnerRetirement'
			}
		}
		catch { $record.failure = $_.Exception.Message }
		finally {
			if ($playing -and !$owner.process.HasExited) {
				try { $record.playExit = (& $rpc 'play.exit').data }
				catch { $record.playExitFailure = $_.Exception.Message }
			}
			if ($owner) { $record.process = Close-WaterHost $owner }
			Write-WaterProbeJson (Join-Path $root 'retirement-summary.json') $summary
		}
	}
	if ($summary.cases.Count -eq $recipe.cases.Count -and
		!@($summary.cases | Where-Object status -CNE 'ObservedProtectedOwnerRetirement').Count) {
		$summary.status = 'ObservedAllProtectedOwnerRetirements'
	}
	Write-WaterProbeJson (Join-Path $root 'retirement-summary.json') $summary
	return $summary
}
Export-ModuleMember -Function Invoke-WaterInteractionRetirementReplay
