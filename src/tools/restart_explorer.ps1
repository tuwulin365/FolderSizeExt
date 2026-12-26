param([int]$WaitSeconds = 5)
# Kills every explorer.exe and starts a fresh shell.
# The new shell is launched through Task Scheduler: a plain Start-Process from a PowerShell that
# lives in a kill-on-close Job (IDE sandboxes do that) makes explorer a child of this script, and it
# dies the moment the script returns - which looks exactly like an explorer crash loop.
$ErrorActionPreference = 'Continue'
Get-Process explorer -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false
Start-Sleep -Seconds 2
$script = Join-Path $PSScriptRoot 'start_via_task.ps1'
powershell -NoProfile -ExecutionPolicy Bypass -File $script -Exe 'C:\Windows\explorer.exe' -TaskName 'FolderSizeExtTestShell' -ProcessName 'explorer'
Start-Sleep -Seconds $WaitSeconds
Get-Process explorer | Select-Object Id, StartTime, Responding | Format-Table -AutoSize
