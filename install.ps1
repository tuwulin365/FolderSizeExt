# Install FolderSizeExt: ask where to put it, copy the binaries into <chosen>\FolderSizeExt, create a
# Startup shortcut for the agent, and start the agent right away (it injects into every running
# explorer.exe).
# Usage: .\install.ps1 [-InstallDir <path>] [-Config Release|Debug]
#   Without -InstallDir a folder picker opens; the program is installed into a "FolderSizeExt"
#   subfolder of whatever is chosen (created if missing). Pass -InstallDir to skip the dialog - the
#   path is then used exactly as given.
param(
    [string]$InstallDir = '',
    [string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$src  = Join-Path $root "build\$Config"

# ---- 1. Locate the built files ----
$binaries = 'FolderSizeAgent.exe','FolderSizeHook.dll','dbghelp.dll','symsrv.dll','hookstat.exe'
foreach ($f in $binaries) { if (-not (Test-Path (Join-Path $src $f))) { throw "missing $f - run .\build.ps1 first" } }
if (-not (Test-Path (Join-Path $root 'uninstall.ps1'))) { throw 'missing uninstall.ps1 next to install.ps1' }

# Resolves the folder FolderSizeExt is currently installed in, from the Startup shortcut. Empty if
# not installed. The hook DLL finds its .ini and symbol cache next to itself, so the shortcut is the
# only place the install path is recorded.
function Get-PreviousInstallDir {
    $lnk = Join-Path ([Environment]::GetFolderPath('Startup')) 'FolderSizeExt.lnk'
    if (-not (Test-Path $lnk)) { return $null }
    $target = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath
    if ($target) { return (Split-Path -Parent $target) }
    return $null
}

# ---- 2. Ask for the parent folder (unless -InstallDir was given) ----
if (-not $InstallDir) {
    Add-Type -AssemblyName System.Windows.Forms
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description  = 'Select the folder to install FolderSizeExt into (a "FolderSizeExt" subfolder will be created)'
    $dlg.ShowNewFolderButton = $true
    # Open on the parent of the previous install if there is one, else on D:\ (or the system drive).
    $prev = Get-PreviousInstallDir
    if ($prev) { $dlg.SelectedPath = (Split-Path -Parent $prev) }
    elseif (Test-Path 'D:\') { $dlg.SelectedPath = 'D:\' }
    else { $dlg.SelectedPath = [IO.Path]::GetPathRoot($env:SystemDrive) }
    $owner = New-Object System.Windows.Forms.Form -Property @{ TopMost = $true; TopLevel = $true }
    $result = $dlg.ShowDialog($owner)
    $owner.Dispose()
    if ($result -ne [System.Windows.Forms.DialogResult]::OK) {
        Write-Host 'Install cancelled.'
        exit 0
    }
    $InstallDir = Join-Path $dlg.SelectedPath 'FolderSizeExt'
}

# ---- 3. Stop a running agent (it holds no locks on explorer, but a stale one would race the new one) ----
Get-Process FolderSizeAgent -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false
# The new agent exits immediately if the single-instance mutex still exists. After a kill the
# kernel needs a moment to release the handle, so wait until the process is really gone, then
# give the mutex a moment more.
$deadline = (Get-Date).AddSeconds(5)
while ((Get-Date) -lt $deadline -and (Get-Process FolderSizeAgent -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 100 }
Start-Sleep -Milliseconds 800

# ---- 4. Copy into the install dir ----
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
foreach ($f in $binaries) { Copy-Item (Join-Path $src $f) (Join-Path $InstallDir $f) -Force }
# The uninstaller lives in the install dir so it works without the source tree. It defaults to its
# own folder, so it can be run by double-click (right-click -> Run with PowerShell).
Copy-Item (Join-Path $root 'uninstall.ps1') (Join-Path $InstallDir 'uninstall.ps1') -Force
# Settings file: created once, never rewritten (the user may have edited it). Keys added in later
# versions are appended if missing so an upgrade keeps the user's choices.
# ANSI encoding on purpose: GetPrivateProfileString does not recognise a section header that follows
# a UTF-8 BOM, and PowerShell 5.1's "UTF8" writes one. The file is ASCII-only anyway.
$ini = Join-Path $InstallDir 'FolderSizeHook.ini'
function Add-MissingIniKey([string]$text, [string]$key, [string]$value) {
    if ($text -notmatch "(?m)^\s*$key\s*=") {
        $text = $text -replace '(\[FolderSize\]\s*\r?\n)', "`$1$key=$value`r`n"
        if ($text -notmatch "(?m)^\s*$key\s*=") { $text += "`r`n$key=$value`r`n" }   # section header not found: append
        Write-Host "Added $key to the settings file"
    }
    return $text
}
if (-not (Test-Path $ini)) {
    @'
[FolderSize]
; Folder sizes.  auto = "N KB" below 1 MB, then "N.N MB" / "N.NN GB" ("3.49 GB"). Default.
;                kb   = Explorer's native text, always "N KB" ("3,667,788 KB").
FolderUnit=auto
; File sizes, same values. Only the displayed text changes; sorting still uses the numeric size.
FileUnit=auto
; After changing either key run:  hookstat.exe --reload   (or restart Explorer).
'@ | Set-Content -Path $ini -Encoding Default
} else {
    $iniText = [IO.File]::ReadAllText($ini)
    $iniText = Add-MissingIniKey $iniText 'FolderUnit' 'auto'
    $iniText = Add-MissingIniKey $iniText 'FileUnit'    'auto'
    [IO.File]::WriteAllText($ini, $iniText, [Text.Encoding]::Default)
}
Write-Host "Installed to $InstallDir"

# ---- 5. Startup shortcut (per-user, no service, no registry Run key) ----
$startup = [Environment]::GetFolderPath('Startup')
$lnk = Join-Path $startup 'FolderSizeExt.lnk'
$ws = New-Object -ComObject WScript.Shell
$sc = $ws.CreateShortcut($lnk)
$sc.TargetPath = Join-Path $InstallDir 'FolderSizeAgent.exe'
$sc.WorkingDirectory = $InstallDir
$sc.WindowStyle = 1           # normal - the agent is a GUI-subsystem binary and shows no window at all
$sc.Description = 'FolderSizeExt - shows folder sizes in Explorer via Everything'
$sc.Save()
Write-Host "Startup shortcut: $lnk"

# ---- 6. Start now ----
Start-Process -FilePath (Join-Path $InstallDir 'FolderSizeAgent.exe') -WorkingDirectory $InstallDir
Start-Sleep -Seconds 3
$agent = Get-Process FolderSizeAgent -ErrorAction SilentlyContinue
if (-not $agent) { throw 'agent did not start' }
Write-Host "Agent running (pid $($agent.Id)). Open any folder in Details view - the Size column now shows folder sizes."
Write-Host ""
Write-Host "NOTE: some security software flags DLL injection into explorer.exe. Huorong 5.0.78.6 (UAC off) does not;"
Write-Host "      if yours prompts about FolderSizeAgent.exe, choose 'allow' / add it to the trust zone."
