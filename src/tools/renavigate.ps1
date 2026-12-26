param([string]$Path = 'C:\out\fs_test', [string]$Detour = 'C:\out')
$ErrorActionPreference = 'Continue'
$shell = New-Object -ComObject Shell.Application
$w = $null
foreach ($x in $shell.Windows()) { try { if ($x.Document.Folder.Self.Path -eq $Path) { $w = $x } } catch {} }
if (-not $w) { Write-Host "window for $Path not found"; exit 1 }
# Navigate away and back: forces a fresh enumeration instead of a repaint.
$w.Navigate($Detour)
Start-Sleep -Seconds 2
$w.Navigate($Path)
Start-Sleep -Seconds 3
try { $w.Document.CurrentViewMode = 4 } catch {}
Start-Sleep -Seconds 1
Write-Host "re-navigated to $Path"
