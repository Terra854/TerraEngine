// Validation-only foreground operations. DPI pixel extent uses the maintained
// Tests/Tools/Water/WaterOwnedWindow.psm1 owner-checked implementation.
using System;
using System.Runtime.InteropServices;
public static class WaterPerfOwnedWindow {
	[DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
	[DllImport("user32.dll")] private static extern bool SetForegroundWindow(IntPtr h);
	[DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
	private static bool Owns(IntPtr h,int pid) {uint actual;return h!=IntPtr.Zero&&GetWindowThreadProcessId(h,out actual)!=0&&actual==(uint)pid;}
	public static bool Focus(IntPtr h,int pid) {return Owns(h,pid)&&SetForegroundWindow(h);}
	public static bool IsForeground(IntPtr h,int pid) {return Owns(h,pid)&&GetForegroundWindow()==h;}
}
