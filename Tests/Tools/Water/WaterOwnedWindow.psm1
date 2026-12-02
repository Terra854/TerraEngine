#requires -Version 7.4
# Resize only the window created by the standalone fixture process. Native
# settings and readback still establish the actual Vulkan raster extent.
function Set-WaterOwnedClientExtent {
	[CmdletBinding()]
	param(
		[Parameter(Mandatory)][Diagnostics.Process]$Process,
		[ValidateRange(1,16384)][int]$Width,
		[ValidateRange(1,16384)][int]$Height
	)
	if (!$IsWindows) { throw 'The installed Water window helper requires Windows.' }
	if (!('TerraEngineWaterTestWindow' -as [type])) {
		Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TerraEngineWaterTestWindow
{
	[StructLayout(LayoutKind.Sequential)]
	private struct Rect { public int Left, Top, Right, Bottom; }

	[DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out Rect rect);
	[DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect rect);
	[DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
	[DllImport("user32.dll")] private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
	[DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr window, IntPtr after,
		int x, int y, int width, int height, uint flags);

	public static bool Matches(IntPtr window, int process, int width, int height)
	{
		// Read pixels even when the calling PowerShell is DPI-virtualized.
		IntPtr previous = SetThreadDpiAwarenessContext(new IntPtr(-4));
		try
		{
			return Owns(window, process) && GetClientRect(window, out Rect client)
				&& client.Right - client.Left == width && client.Bottom - client.Top == height;
		}
		finally { if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous); }
	}

	public static bool Resize(IntPtr window, int process, int width, int height)
	{
		IntPtr previous = SetThreadDpiAwarenessContext(new IntPtr(-4));
		try
		{
			if (!Owns(window, process) || !GetClientRect(window, out Rect client) || !GetWindowRect(window, out Rect outer))
				return false;
			const uint preservePositionOrderAndFocus = 0x0002 | 0x0004 | 0x0010;
			return SetWindowPos(window, IntPtr.Zero, 0, 0,
				width + (outer.Right - outer.Left) - (client.Right - client.Left),
				height + (outer.Bottom - outer.Top) - (client.Bottom - client.Top),
				preservePositionOrderAndFocus);
		}
		finally { if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous); }
	}

	private static bool Owns(IntPtr window, int process)
	{
		return window != IntPtr.Zero && GetWindowThreadProcessId(window, out uint actual) != 0
			&& actual == (uint)process;
	}
}
'@
	}

	# MainWindowHandle can be zero until the normal launcher creates its HWND.
	$clock = [Diagnostics.Stopwatch]::StartNew()
	do {
		if ($Process.HasExited) { throw 'The owned player exited before creating its requested window.' }
		$Process.Refresh()
		$window = $Process.MainWindowHandle
		if ([TerraEngineWaterTestWindow]::Matches($window, $Process.Id, $Width, $Height)) { return }
		$null = [TerraEngineWaterTestWindow]::Resize($window, $Process.Id, $Width, $Height)
		Start-Sleep -Milliseconds 100
	} while ($clock.Elapsed.TotalSeconds -lt 30)
	throw "The owned player window did not reach the required ${Width}×${Height} client extent."
}

Export-ModuleMember -Function Set-WaterOwnedClientExtent
