param([string]$Path = 'C:\')
$shell = New-Object -ComObject Shell.Application
$shell.Open($Path)
Start-Sleep -Seconds 4
$w = $null
foreach ($x in $shell.Windows()) { try { if ($x.Document.Folder.Self.Path -eq $Path) { $w = $x } } catch {} }
if (-not $w) { Write-Host "window for $Path not found"; exit 1 }
try { $w.Document.CurrentViewMode = 4 } catch { Write-Host "viewmode: $_" }
Write-Host "opened $Path hwnd=$($w.HWND)"
