# Lists every open Explorer folder window with the path it shows.
$ErrorActionPreference = 'Continue'
$shell = New-Object -ComObject Shell.Application
foreach ($x in $shell.Windows()) {
    try { Write-Host ("hwnd={0,-8} {1}" -f $x.HWND, $x.Document.Folder.Self.Path) } catch {}
}
