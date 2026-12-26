# FolderSizeExt build script. MSVC + Windows SDK only (Detours requires MSVC/clang-cl).
# Usage: .\build.ps1 [-Config Release|Debug]
param(
    [string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

# ---- Locate toolchain (override via env: VSMSVC, WINKIT) ----
if (-not $env:VSMSVC) {
    $cands = Get-ChildItem 'D:\IDE\VisualStudio\2022\*\VC\Tools\MSVC\*' -Directory -ErrorAction SilentlyContinue |
             Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } |
             Sort-Object { [version]$_.Name } -Descending
    if (-not $cands) { throw 'MSVC not found; set $env:VSMSVC to the VC\Tools\MSVC\<ver> directory' }
    $env:VSMSVC = $cands[0].FullName
}
if (-not $env:WINKIT) { $env:WINKIT = 'D:\Windows Kits\10' }
if (-not $env:WINKITVER) {
    $inc = Get-ChildItem "$($env:WINKIT)\Include" -Directory -ErrorAction SilentlyContinue |
           Where-Object { Test-Path "$($_.FullName)\um\Windows.h" } | Sort-Object Name -Descending | Select-Object -First 1
    if (-not $inc) { throw 'Windows SDK not found; set $env:WINKIT to the Windows Kits\10 directory' }
    $env:WINKITVER = $inc.Name
}
$msvc = $env:VSMSVC
$sdk  = $env:WINKIT
$sdkv = $env:WINKITVER
$cl = "$msvc\bin\Hostx64\x64\cl.exe"
$env:INCLUDE = "$msvc\include;$sdk\Include\$sdkv\ucrt;$sdk\Include\$sdkv\shared;$sdk\Include\$sdkv\um;$sdk\Include\$sdkv\winrt"
$env:LIB = "$msvc\lib\x64;$sdk\Lib\$sdkv\ucrt\x64;$sdk\Lib\$sdkv\um\x64"
$env:PATH = "$msvc\bin\Hostx64\x64;" + $env:PATH

$out = "$root\build\$Config"
$obj = "$root\build\obj\$Config"
New-Item -ItemType Directory -Force -Path $out, $obj | Out-Null

# The hook DLL cannot be overwritten while explorer.exe has it mapped. Detect this up front with a
# clear message instead of a cryptic LNK1104 from the linker.
$dllPath = "$out\FolderSizeHook.dll"
if (Test-Path $dllPath) {
    try {
        $fs = [IO.File]::Open($dllPath, 'Open', 'ReadWrite', 'None')
        $fs.Close()
    } catch {
        $holders = Get-Process explorer -ErrorAction SilentlyContinue | Where-Object {
            $_.Modules | Where-Object { $_.FileName -ieq $dllPath }
        } | Select-Object -ExpandProperty Id
        if ($holders) {
            throw "FolderSizeHook.dll is loaded by explorer.exe (pid $($holders -join ', ')). Restart Explorer first (taskkill /f /im explorer.exe; start explorer.exe) or run uninstall.ps1, then rebuild."
        }
        throw "FolderSizeHook.dll is locked by another process. Close it and rebuild."
    }
}

# Static CRT everywhere: the hook DLL must not depend on vcruntime140.dll inside explorer.exe.
$cxx = @('/nologo','/W4','/EHsc','/DUNICODE','/D_UNICODE','/MT','/Zi','/Gy','/std:c++17','/D_WIN32_WINNT=0x0A00')
if ($Config -eq 'Debug') { $cxx += '/Od' } else { $cxx += '/O2' }

# NOTE: the parameter must not be named $Args - that is PowerShell's automatic variable and
# binding to it silently yields an empty array (cl then prints its usage banner and exits 0).
function Invoke-Cl([string[]]$ClArgs) {
    & $cl @ClArgs 2>&1 | ForEach-Object { Write-Host "    $_" }
    if ($LASTEXITCODE -ne 0) { throw "cl failed ($LASTEXITCODE)" }
}

Write-Host "=== detours ==="
# uimports.cpp is a fragment that creatwth.cpp #includes; it must not be compiled on its own.
$detours = Get-ChildItem "$root\third_party\detours" -Filter '*.cpp' | Where-Object { $_.Name -ne 'uimports.cpp' } | ForEach-Object { $_.FullName }
Push-Location "$root\third_party\detours"
try {
    $detourObjs = @()
    foreach ($s in $detours) {
        $name = [IO.Path]::GetFileNameWithoutExtension($s)
        $o = "$obj\detours_$name.obj"
        Invoke-Cl (@($cxx) + @("/c", "/I`"$root\third_party\detours`"", "/Fo`"$o`"", "`"$s`""))
        $detourObjs += $o
    }
} finally { Pop-Location }

Write-Host "=== FolderSizeHook.dll ==="
$hookSrcs = @('src\hook\dllmain.cpp','src\hook\hooks.cpp','src\hook\everything_pipe.cpp','src\hook\path_utils.cpp','src\common\symbol_resolver.cpp') |
    ForEach-Object { "$root\$_" }
Invoke-Cl (@($cxx) + @("/I`"$root\third_party\detours`"", "/I`"$root\src\common`"", "/Fo`"$obj\\`"", "/LD") + $hookSrcs + $detourObjs + @(
    "/link", "/OUT:`"$out\FolderSizeHook.dll`"", "/PDB:`"$out\FolderSizeHook.pdb`"",
    "user32.lib", "ole32.lib", "shell32.lib", "shlwapi.lib", "propsys.lib", "/DEF:`"$root\src\hook\FolderSizeHook.def`"", "/INCREMENTAL:NO"))

Write-Host "=== FolderSizeAgent.exe ==="
# GUI subsystem: no console window. The entry point is forced to wmainCRTStartup so wmain() stays as is.
Invoke-Cl (@($cxx) + @("/Fo`"$obj\\`"", "/Fe`"$out\FolderSizeAgent.exe`"") + @("$root\src\agent\main.cpp") + @(
    "/link", "/PDB:`"$out\FolderSizeAgent.pdb`"", "/SUBSYSTEM:WINDOWS", "/ENTRY:wmainCRTStartup", "user32.lib", "ole32.lib", "shell32.lib", "advapi32.lib", "psapi.lib", "/INCREMENTAL:NO"))

Write-Host "=== symtest.exe ==="
Invoke-Cl (@($cxx) + @("/I`"$root\src\common`"", "/Fo`"$obj\\`"", "/Fe`"$out\symtest.exe`"") + @("$root\src\common\symbol_resolver.cpp", "$root\src\tools\symtest.cpp") + @(
    "/link", "/PDB:`"$out\symtest.pdb`"", "/INCREMENTAL:NO"))

Write-Host "=== symprobe.exe ==="
Invoke-Cl (@($cxx) + @("/I`"$root\src\common`"", "/Fo`"$obj\\`"", "/Fe`"$out\symprobe.exe`"") + @("$root\src\common\symbol_resolver.cpp", "$root\src\tools\symprobe.cpp") + @(
    "/link", "/PDB:`"$out\symprobe.pdb`"", "/INCREMENTAL:NO"))

Write-Host "=== fmtsize.exe ==="
Invoke-Cl (@($cxx) + @("/Fo`"$obj\\`"", "/Fe`"$out\fmtsize.exe`"") + @("$root\src\tools\fmtsize.cpp") + @(
    "/link", "/PDB:`"$out\fmtsize.pdb`"", "propsys.lib", "shlwapi.lib", "ole32.lib", "/INCREMENTAL:NO"))

Write-Host "=== check_sizes.exe ==="
Invoke-Cl (@($cxx) + @("/Fo`"$obj\\`"", "/Fe`"$out\check_sizes.exe`"") + @("$root\src\tools\check_sizes.cpp", "$root\src\hook\everything_pipe.cpp") + @(
    "/link", "/PDB:`"$out\check_sizes.pdb`"", "/INCREMENTAL:NO"))

Write-Host "=== hookstat.exe ==="
Invoke-Cl (@($cxx) + @("/Fo`"$obj\\`"", "/Fe`"$out\hookstat.exe`"") + @("$root\src\tools\hookstat.cpp") + @(
    "/link", "/PDB:`"$out\hookstat.pdb`"", "psapi.lib", "advapi32.lib", "shlwapi.lib", "/INCREMENTAL:NO"))

# Ship the symbol engine next to the binaries: dbghelp.dll + symsrv.dll must be the matching pair
# from the Windows SDK debuggers (system32's dbghelp is older and cannot use symsrv).
$dbg = "$sdk\Debuggers\x64"
foreach ($d in 'dbghelp.dll','symsrv.dll') {
    $src = if (Test-Path "$dbg\$d") { "$dbg\$d" } else { "C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\$d" }
    if (-not (Test-Path $src)) { throw "$d not found; install Windows SDK 'Debugging Tools for Windows'" }
    Copy-Item $src "$out\$d" -Force
}

Write-Host ""
Write-Host "Output: $out"
Get-ChildItem $out -File | Select-Object Name, Length | Format-Table -AutoSize
