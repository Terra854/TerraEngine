#requires -Version 7.4
<#
.SYNOPSIS
Verify the ordinary Scene View 4x resolve with the camera underwater looking
down, so the volume stage owns the output without a Water surface draw.
.DESCRIPTION
Requires the Testing install, a free MCP port, an interactive Windows desktop
and TERRAENGINE_WATER_NATIVE_ACCEPTANCE=1. Use a fresh evidence directory.
#>
[CmdletBinding()]
param(
	[Parameter(Mandatory)][string]$InstallRoot,
	[Parameter(Mandatory)][string]$OutputDirectory,
	[Parameter(Mandatory)][string]$AdapterUuid,
	[ValidateRange(1024,65535)][int]$Port=43240
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$module=Import-Module (Join-Path $PSScriptRoot 'WaterPoolReplay.psm1') -PassThru
& $module {
	param($Installed,$Output,$Adapter,$OwnedPort)
	$plan=New-WaterPoolRunPlan -InstallRoot $Installed -OutputDirectory $Output -AdapterUuid $Adapter -FixtureId 'pool-plunge'
	$result=@{schemaVersion=1;grade='Unverified';case='SceneVolumeOnly4x';adapterUuid=$Adapter;frame=$null;failure=$null}
	$session=$null
	try {
		$session=Invoke-WaterPoolEditorSetup -Plan $plan -Port $OwnedPort
		$arguments=@{lifecycle=$null;view=$null;baseRevision=$null;values=@(@{id=64;value=4})}
		$graphics=(Invoke-WaterPoolTool $OwnedPort 'scene_view.graphics.get' @{} $session.rpcLog).data
		$arguments.lifecycle=$graphics.lifecycle
		$arguments.view=$graphics.view
		$arguments.baseRevision=$graphics.revision
		$requested=(Invoke-WaterPoolTool $OwnedPort 'scene_view.graphics.request' $arguments $session.rpcLog).data.receipt
		$applied=Wait-WaterPoolCondition $session.owner.process 'qualified Scene View 4x receipt' {
			$receipt=(Invoke-WaterPoolTool $OwnedPort 'scene_view.graphics.receipt' @{graphicsRequestId=$requested.graphicsRequestId} $session.rpcLog).data.receipt
			if($receipt.reason -ne 0) { throw $receipt.detail }
			if([uint64]$receipt.appliedFrameId -gt 0) { $receipt }
		}
		$null=Invoke-WaterPoolTool $OwnedPort 'scene_view.trace.start' @{} $session.rpcLog
		$cell=@{x='0';y='0';z='0'}
		# Stay in the authored 2 x 3 x 1.5 m volume. A nearly downward
		# camera keeps the entire flat surface behind the frustum.
		$pose=@{
			position=@{cell=$cell;offsetMetres=@(0.0,-0.55,0.0)}
			focus=@{cell=$cell;offsetMetres=@(0.0,-1.4,0.11)}
		}
		$queued=(Invoke-WaterPoolTool $OwnedPort 'scene_view.camera.set' $pose $session.rpcLog).data.state
		$nativePath=Join-Path $session.root 'stderr.log'
		$result.frame=Wait-WaterPoolCondition $session.owner.process 'same-frame 4x volume-only composited output' {
			$reply=Invoke-WaterPoolTool $OwnedPort 'scene_view.capture' @{freshness='latestCompleted';imageStage='composited';includeOverlays=$false} $session.rpcLog
			$capture=$reply.data
			if(!$capture.backendReadback -or $capture.deterministicFallback -or $capture.backendTarget.dedicatedCaptureTarget -or
				$capture.sourceKind -cne 'scene_view' -or $capture.imageStage -cne 'composited' -or
				[uint64]$capture.frameId -lt [uint64]$applied.appliedFrameId -or $reply.images.Count -ne 1) { return }
			$trace=(Invoke-WaterPoolTool $OwnedPort 'scene_view.trace.get' @{afterSequence='0';limit=1024} $session.rpcLog).data.trace
			$joined=Find-WaterCommissionPoseJoin $trace $capture ([string]$queued.queuedPoseSequence) -AaMode 4
			if(!$joined -or !$joined.uiCompletionObserved) { return }
			$native=Read-WaterPoolTrace $nativePath
			$devices=@($native | Where-Object kind -ceq 'adapter-selected')
			if($devices.Count -ne 1 -or $devices[0].deviceUuid -cne $Adapter) { return }
			$admitted=@($native | Where-Object {
				$_.kind -ceq 'view-admitted' -and [string]$_.frame -ceq [string]$capture.frameId -and
				$_.outputKind -eq 1 -and $_.aaMode -eq 4 -and $_.samples -eq 4 -and $_.waterDemand -and
				$_.waterVolumeRecorded -and $_.waterRecorded -and $_.waterTriangles -eq 0
			})
			if($admitted.Count -ne 1) { return }
			$view=$admitted[0]
			$completed=@($native | Where-Object {
				$_.kind -ceq 'water-volume-completed' -and $_.frame -eq $view.frame -and
				$_.renderer -eq $view.renderer -and $_.backend -eq $view.backend -and $_.view -eq $view.view -and
				$_.sourceTarget -eq $view.sourceTarget -and $_.waterTarget -eq $view.waterTarget -and
				$_.waterRevision -eq $view.waterRevision -and $_.waterEpoch -eq $view.waterEpoch -and $_.waterTick -eq $view.waterTick -and
				$_.useEpoch -gt 0 -and $_.observedEpoch -ge $_.useEpoch
			})
			if($completed.Count -ne 1) { return }
			$imagePath=Join-Path $plan.root 'scene-volume-only-4x.png'
			[IO.File]::WriteAllBytes($imagePath,[Convert]::FromBase64String($reply.images[0].data))
			@{admitted=$view;completed=$completed[0];captured=$capture;pose=$joined;adapter=$devices[0];
				image=Get-WaterPoolArtifact $plan.root $imagePath}
		} 25
	} catch {
		$result.failure=$_.Exception.Message
	} finally {
		if($null -ne $session) {
			$result.process=Close-WaterPoolEditor $session
			# Native trace uses stderr, while Vulkan's engine logger can write to
			# stdout. A synchronization error may have no VUID in its message.
			$logs=@((Join-Path $session.root 'stdout.log'), (Join-Path $session.root 'stderr.log'))
			$result.diagnostics=@(Select-String -LiteralPath $logs -Pattern '\[ERROR\].*\[Vulkan\]|VUID-|Validation Error|SYNC-HAZARD-|VK_ERROR_' |
				ForEach-Object Line)
		}
	}
	if($result.frame -and !$result.diagnostics.Count) { $result.grade='ObservedCompletedVolumeOnly4x' }
	elseif($result.frame) { $result.grade='FailedValidation' }
	Write-WaterProbeJson (Join-Path $plan.root 'volume-only-4x.json') $result
	if($result.grade -cne 'ObservedCompletedVolumeOnly4x') { throw "Volume-only 4x evidence is $($result.grade). $($result.failure)" }
	$result
} $InstallRoot $OutputDirectory $AdapterUuid $Port
