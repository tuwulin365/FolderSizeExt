# Install FolderSizeExt: copy binaries to the install dir, create a Startup shortcut for the agent,
# and start the agent right away (it injects into every running explorer.exe).
# Usage: .\install.ps1 [-InstallDir <path>] [-Config Release|Debug]
param(
    [string]$InstallDir = 'D:\Program Files\FolderSizeExt',
    [string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$src  = Join-Path $root "build\$Config"

# ---- 1. Locate the built files ----
$required = 'FolderSizeAgent.exe','FolderSizeHook.dll','dbghelp.dll','symsrv.dll','hookstat.exe'
foreach ($f in $required) { if (-not (Test-Path (Join-Path $src $f))) { throw "missing $f - run .\build.ps1 first" } }

# ---- 2. Stop a running agent (it holds no locks on explorer, but a stale one would race the new one) ----
Get-Process FolderSizeAgent -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false
# The new agent exits immediately if the single-instance mutex still exists. After a kill the
# kernel needs a moment to release the handle, so wait until the process is really gone, then
# give the mutex a moment more.
$deadline = (Get-Date).AddSeconds(5)
while ((Get-Date) -lt $deadline -and (Get-Process FolderSizeAgent -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 100 }
Start-Sleep -Milliseconds 800

# ---- 3. Copy into the install dir ----
# A previously installed hook DLL is mapped inside explorer.exe and cannot be overwritten. Check
# before touching anything so a failed install never leaves a half-updated directory.
$installedDll = Join-Path $InstallDir 'FolderSizeHook.dll'
if (Test-Path $installedDll) {
    $locked = $false
    try { $fs = [IO.File]::Open($installedDll, 'Open', 'ReadWrite', 'None'); $fs.Close() } catch { $locked = $true }
    if ($locked) {
        throw @"
FolderSizeHook.dll in the install dir is currently loaded by explorer.exe and cannot be replaced.
Close all Explorer windows, then restart Explorer before installing:
    taskkill /f /im explorer.exe
    start explorer.exe
"@
    }
}
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
foreach ($f in $required) { Copy-Item (Join-Path $src $f) (Join-Path $InstallDir $f) -Force }
# Settings file: written once, never overwritten (the user may have edited Unit).
# ANSI encoding on purpose: GetPrivateProfileString does not recognise a section header that follows
# a UTF-8 BOM, and PowerShell 5.1's "UTF8" writes one. The file is ASCII-only anyway.
$ini = Join-Path $InstallDir 'FolderSizeHook.ini'
if (-not (Test-Path $ini)) {
    @'
[FolderSize]
; Unit = kb   -> Explorer's native text: always "N KB" ("3,667,788 KB"). Default.
; Unit = auto -> "N KB" below 1 MB, then "N.N MB" / "N.NN GB" ("3.49 GB").
; After changing it run:  hookstat.exe --reload   (or restart Explorer).
Unit=kb
'@ | Set-Content -Path $ini -Encoding Default
}
Write-Host "Installed to $InstallDir"

# ---- 4. Startup shortcut (per-user, no service, no registry Run key) ----
$startup = [Environment]::GetFolderPath('Startup')
$lnk = Join-Path $startup 'FolderSizeExt.lnk'
$ws = New-Object -ComObject WScript.Shell
$sc = $ws.CreateShortcut($lnk)
$sc.TargetPath = Join-Path $InstallDir 'FolderSizeAgent.exe'
$sc.WorkingDirectory = $InstallDir
$sc.WindowStyle = 7           # minimized - the agent is a console app; keep it out of the way
$sc.Description = 'FolderSizeExt - shows folder sizes in Explorer via Everything'
$sc.Save()
Write-Host "Startup shortcut: $lnk"

# ---- 5. Start now ----
Start-Process -FilePath (Join-Path $InstallDir 'FolderSizeAgent.exe') -WorkingDirectory $InstallDir -WindowStyle Minimized
Start-Sleep -Seconds 3
$agent = Get-Process FolderSizeAgent -ErrorAction SilentlyContinue
if (-not $agent) { throw 'agent did not start' }
Write-Host "Agent running (pid $($agent.Id)). Open any folder in Details view - the Size column now shows folder sizes."
Write-Host ""
Write-Host "NOTE: some security software flags DLL injection into explorer.exe. Huorong 5.0.78.6 (UAC off) does not;"
Write-Host "      if yours prompts about FolderSizeAgent.exe, choose 'allow' / add it to the trust zone."
