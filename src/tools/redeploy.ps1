param()
$ErrorActionPreference = 'Continue'
# Full rebuild + reinstall cycle that is safe from a Job-contained terminal: stop agent, restart
# explorer (releases the DLL lock), build, install, and relaunch the agent via Task Scheduler so it
# outlives this PowerShell.
Get-Process FolderSizeAgent -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false
& "$PSScriptRoot\restart_explorer.ps1" -WaitSeconds 4 | Out-Null
$r = & "$PSScriptRoot\..\..\build.ps1" 2>&1 | Select-String -Pattern 'error|warning'
if ($r) { Write-Host "BUILD ISSUES:"; $r; exit 1 }
Write-Host "build: clean"
& "$PSScriptRoot\..\..\install.ps1" | Select-Object -First 1
Copy-Item "$PSScriptRoot\..\..\build\Release\hookstat.exe" 'D:\Program Files\FolderSizeExt\hookstat.exe' -Force
# install.ps1 starts the agent with Start-Process, which the Job kills when install.ps1 returns.
# start_via_task starts one that survives (the single-instance mutex prevents a second copy).
& "$PSScriptRoot\start_via_task.ps1"
