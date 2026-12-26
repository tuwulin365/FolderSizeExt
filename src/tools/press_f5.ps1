param([string]$Path = 'C:\')
$ErrorActionPreference = 'Continue'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class F5K {
    [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeoutW(IntPtr h, uint m, IntPtr w, IntPtr l, uint f, uint t, out IntPtr r);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder sb, int n);
    public delegate bool EnumProc(IntPtr h, IntPtr lp);
    public static IntPtr FindDefView(IntPtr top) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(top, (h, lp) => {
            var sb = new System.Text.StringBuilder(64); GetClassNameW(h, sb, 64);
            if (sb.ToString() == "SHELLDLL_DefView") { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@
$shell = New-Object -ComObject Shell.Application
$w = $null
foreach ($x in $shell.Windows()) { try { if ($x.Document.Folder.Self.Path -eq $Path) { $w = $x } } catch {} }
if (-not $w) { Write-Host "window for $Path not found"; exit 1 }
$h = [IntPtr]$w.HWND
$target = [F5K]::FindDefView($h)
if ($target -eq [IntPtr]::Zero) { $target = $h }
$r = [IntPtr]::Zero
$sw = [Diagnostics.Stopwatch]::StartNew()
[void][F5K]::SendMessageTimeoutW($target, 0x0100, [IntPtr]0x74, [IntPtr]0, 2, 5000, [ref]$r)
[void][F5K]::SendMessageTimeoutW($target, 0x0101, [IntPtr]0x74, [IntPtr]0, 2, 5000, [ref]$r)
$sw.Stop()
Write-Host "F5 -> $Path  roundtrip $($sw.ElapsedMilliseconds) ms"
