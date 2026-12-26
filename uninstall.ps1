# Uninstall FolderSizeExt: stop the agent, remove the Startup shortcut and the install dir.
# Hooks that are already loaded inside explorer.exe stay in memory until Explorer restarts (they
# become inert once the agent is gone only after a restart; removing the files stops any new
# injection). Explorer is NOT restarted automatically - see the note at the end.
# Usage: .\uninstall.ps1 [-InstallDir <path>]
param(
    [string]$InstallDir = 'D:\Program Files\FolderSizeExt'
)
$ErrorActionPreference = 'Continue'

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

$kept = @()
if (Test-Path $InstallDir) {
    # Remove everything we can; files mapped by explorer.exe (the hook DLL and the dbghelp pair it
    # loaded) stay locked until Explorer restarts. Collect them so the summary is accurate.
    Get-ChildItem $InstallDir -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object {
        $f = $_.FullName
        try { Remove-Item $f -Force -ErrorAction Stop } catch { $kept += $f }
    }
    Get-ChildItem $InstallDir -Recurse -Directory -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | ForEach-Object {
        try { Remove-Item $_.FullName -Force -Recurse -ErrorAction Stop } catch { }
    }
    try { Remove-Item $InstallDir -Force -Recurse -ErrorAction Stop; Write-Host "Removed $InstallDir" }
    catch {
        Write-Host "Install dir kept (files still mapped by explorer.exe): $InstallDir"
        foreach ($f in $kept) { Write-Host "  in use: $f" }
        Write-Host "  It will be removable after Explorer restarts."
    }
}

# Take over the console so the message is actually read when launched by double-click.
Write-Host ""
if ($kept.Count) {
    Write-Host "Agent stopped, Startup shortcut removed. $($kept.Count) file(s) remain until Explorer restarts."
} else {
    Write-Host "FolderSizeExt removed."
}
Write-Host "The hook already inside explorer.exe disappears the next time Explorer restarts."
Write-Host "To finish now:  taskkill /f /im explorer.exe  then  start explorer.exe"
