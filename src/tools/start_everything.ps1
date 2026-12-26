param([string]$Exe = 'D:\Program Files\Everything v1.5\Everything.exe', [int]$WaitSeconds = 3)
# Starts Everything detached from this shell (Task Scheduler parent), then verifies the IPC pipe.
# A plain Start-Process from a Job-contained terminal gets Everything killed the moment the script
# returns - which looks like "Everything exits by itself".
$ErrorActionPreference = 'Continue'
& (Join-Path $PSScriptRoot 'start_via_task.ps1') -Exe $Exe -TaskName 'FolderSizeExtTestEverything' -Arguments '-startup' -ProcessName 'Everything'
Start-Sleep -Seconds $WaitSeconds
Write-Host "pipe exists: $(Test-Path '\\.\pipe\Everything IPC')"
