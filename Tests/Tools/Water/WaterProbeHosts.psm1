# Shared process ownership for installed Water editor and runtime fixtures.
Set-StrictMode -Version Latest

function Start-WaterHost([string]$Executable, [string[]]$Arguments, [string]$LogDirectory,
	[hashtable]$ExtraEnvironment = @{}) {
	$null = [IO.Directory]::CreateDirectory($LogDirectory)
	$start = [Diagnostics.ProcessStartInfo]::new($Executable)
	$start.UseShellExecute = $false
	$start.WorkingDirectory = Split-Path -Parent $Executable
	$start.RedirectStandardOutput = $true
	$start.RedirectStandardError = $true
	$start.Environment['TERRAENGINE_GRAPHICS_FIXTURE_DATA_ROOT'] = Join-Path $LogDirectory 'SaveData'
	foreach ($key in $ExtraEnvironment.Keys) { $start.Environment[$key] = $ExtraEnvironment[$key] }
	foreach ($argument in $Arguments) { $start.ArgumentList.Add($argument) }
	$out = [IO.File]::Open((Join-Path $LogDirectory 'stdout.log'), 'CreateNew', 'Write', 'Read')
	$err = [IO.File]::Open((Join-Path $LogDirectory 'stderr.log'), 'CreateNew', 'Write', 'Read')
	try {
		$process = [Diagnostics.Process]::Start($start)
		return @{
			process = $process
			stdout = $out
			stderr = $err
			copyOut = $process.StandardOutput.BaseStream.CopyToAsync($out)
			copyErr = $process.StandardError.BaseStream.CopyToAsync($err)
		}
	}
	catch {
		$out.Dispose()
		$err.Dispose()
		throw
	}
}

function Close-WaterHost($HostProcess) {
	$forced = $false
	try {
		if (!$HostProcess.process.HasExited) {
			$null = $HostProcess.process.CloseMainWindow()
			if (!$HostProcess.process.WaitForExit(8000)) {
				$forced = $true
				$HostProcess.process.Kill($true)
				$HostProcess.process.WaitForExit()
			}
		}
		$null = $HostProcess.copyOut.GetAwaiter().GetResult()
		$null = $HostProcess.copyErr.GetAwaiter().GetResult()
		return @{exitCode = $HostProcess.process.ExitCode; forced = $forced}
	}
	finally {
		$HostProcess.stdout.Dispose()
		$HostProcess.stderr.Dispose()
		$HostProcess.process.Dispose()
	}
}

Export-ModuleMember -Function Start-WaterHost,Close-WaterHost
