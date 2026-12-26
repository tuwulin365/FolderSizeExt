# Uninstall FolderSizeExt: stop the agent, remove the Startup shortcut, and delete the program
# binaries from the install dir. The settings file (FolderSizeHook.ini), the symbol cache
# (symbols\) and the diagnostic logs (foldersize_hook.log / foldersize_agent.log) are kept on
# purpose - a reinstall reuses them.
# Hooks that are already loaded inside explorer.exe stay in memory until Explorer restarts (they
# become inert once the agent is gone only after a restart; removing the files stops any new
# injection). Explorer is NOT restarted automatically - see the note at the end.
# Usage: right-click -> Run with PowerShell, or:  .\uninstall.ps1 [-InstallDir <path>]
#   Defaults to the folder this script lives in (the install dir created by install.ps1).
param(
    [string]$InstallDir = ''
)
$ErrorActionPreference = 'Continue'
if (-not $InstallDir) { $InstallDir = $PSScriptRoot }

Get-Process FolderSizeAgent -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false
Start-Sleep -Milliseconds 300

$lnk = Join-Path ([Environment]::GetFolderPath('Startup')) 'FolderSizeExt.lnk'
if (Test-Path $lnk) { Remove-Item $lnk -Force; Write-Host "Removed shortcut $lnk" }

# Scheduled tasks are only created by src/tools/start_via_task.ps1 (a development aid for terminals
# that run inside a kill-on-close Job). Remove them here too so a dev box is left clean.
Get-ScheduledTask -ErrorAction SilentlyContinue | Where-Object { $_.TaskName -like 'FolderSizeExt*' } | ForEach-Object {
    Unregister-ScheduledTask -TaskName $_.TaskName -Confirm:$false -ErrorAction SilentlyContinue
    Write-Host "Removed scheduled task $($_.TaskName)"
}

# Exactly the files install.ps1 puts here (binaries + this script). Everything else in the folder
# is user data or a cache and stays. Files mapped by explorer.exe (the hook DLL and the dbghelp pair
# it loaded) stay locked until Explorer restarts; collect them so the summary is accurate.
$ours = 'FolderSizeAgent.exe','FolderSizeHook.dll','dbghelp.dll','symsrv.dll','hookstat.exe','uninstall.ps1'
$kept = @()
if (Test-Path $InstallDir) {
    foreach ($f in $ours) {
        $p = Join-Path $InstallDir $f
        if (-not (Test-Path $p)) { continue }
        try { Remove-Item $p -Force -ErrorAction Stop } catch { $kept += $p }
    }
}

# Take over the console so the message is actually read when launched by double-click.
Write-Host ""
if ($kept.Count) {
    Write-Host "Agent stopped, Startup shortcut removed. $($kept.Count) file(s) remain until Explorer restarts:"
    foreach ($f in $kept) { Write-Host "  in use: $f" }
} else {
    Write-Host "FolderSizeExt removed from $InstallDir"
}
Write-Host "Kept for a future reinstall: FolderSizeHook.ini, symbols\, foldersize_hook.log, foldersize_agent.log (if present) in $InstallDir"
Write-Host "The hook already inside explorer.exe disappears the next time Explorer restarts."
Write-Host "To finish now:  taskkill /f /im explorer.exe  then  start explorer.exe"
