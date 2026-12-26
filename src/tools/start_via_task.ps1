param(
    [string]$Exe = '',
    [string]$TaskName = 'FolderSizeExtTest',
    [string]$Arguments = '',
    [string]$ProcessName = 'FolderSizeAgent'
)
# Starts a program through Task Scheduler so that it is NOT a child of this PowerShell process.
# This matters when PowerShell itself runs inside a kill-on-close Job (IDE sandboxes do that):
# anything started with Start-Process dies the moment this script returns. A process launched by
# the Task Scheduler service has svchost.exe as its parent and outlives the shell.
# Default -Exe: the installed FolderSizeAgent (resolved from the Startup shortcut via common.ps1).
$ErrorActionPreference = 'Continue'
if (-not $Exe) {
    . (Join-Path $PSScriptRoot 'common.ps1')
    $Exe = Join-Path (Get-InstallDir) 'FolderSizeAgent.exe'
}
Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
if ($Arguments) { $action = New-ScheduledTaskAction -Execute $Exe -Argument $Arguments -WorkingDirectory (Split-Path $Exe -Parent) }
else            { $action = New-ScheduledTaskAction -Execute $Exe -WorkingDirectory (Split-Path $Exe -Parent) }
$trigger = New-ScheduledTaskTrigger -AtLogOn
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew
# Run as the current user, interactive (no stored password), so it can reach explorer in this session
Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger -Settings $settings -Force | Out-Null
Start-ScheduledTask -TaskName $TaskName
Start-Sleep -Seconds 3
$a = Get-Process $ProcessName -ErrorAction SilentlyContinue | Select-Object -First 1
Write-Host "$ProcessName running: $([bool]$a)$(if ($a) { " pid=$($a.Id)" })"
if ($a) {
    $p  = Get-CimInstance Win32_Process -Filter "ProcessId=$($a.Id)"
    $pp = Get-CimInstance Win32_Process -Filter "ProcessId=$($p.ParentProcessId)" -ErrorAction SilentlyContinue
    Write-Host "$ProcessName parent: $($pp.Name) ($($p.ParentProcessId))"
}
