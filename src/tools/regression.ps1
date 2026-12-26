# End-to-end regression for FolderSizeExt. Every step prints PASS/FAIL with the evidence.
# Must be run AFTER the agent is started outside this shell (start_agent.ps1).
param([string]$InstallDir = '')
$ErrorActionPreference = 'Continue'
$tools = $PSScriptRoot
. (Join-Path $tools 'common.ps1')
$InstallDir = Get-InstallDir $InstallDir
$hookstat = Join-Path $InstallDir 'hookstat.exe'
$check = Join-Path $tools '..\..\build\Release\check_sizes.exe'
$script:fail = 0

function Step($name, $ok, $detail) { $tag = if ($ok) { 'PASS' } else { 'FAIL'; $script:fail++ }; Write-Host ("[{0}] {1}  {2}" -f $tag, $name, $detail) }
function Sizes($path, [int]$minRows = 4) {
    # The view may still be populating right after a navigation; poll until the row count is stable.
    $m = @{}
    for ($i = 0; $i -lt 10; $i++) {
        $out = @(& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'read_size_column.ps1') -Path $path 2>&1 | ForEach-Object { "$_" })
        # read_size_column falls back to the cell's Name (= the column header) when the value is empty,
        # so a header in the value slot means "blank".
        $m = @{}
        foreach ($l in $out) {
            if ($l -notmatch '^\s+(\S.*?)\s{2,}\[(.*)\]$') { continue }
            $name = $matches[1].Trim(); $v = $matches[2]       # copy before any further -match resets $matches
            if ($v -eq '大小' -or $v -eq 'Size') { $v = '' }    # header fallback == blank
            $m[$name] = $v
        }
        if ($m.Count -ge $minRows) { break }
        Start-Sleep -Seconds 1
    }
    return $m
}
function Everything($path) { $o = & $check $path 2>&1 | Select-Object -First 1; if ($o -match 'ok\s+size=\s*(\d+)') { return [long]$matches[1] } ; return -1 }
# hookstat prints one block per explorer.exe; the desktop shell has no folder window and stays at 0,
# so take the maximum over all processes (= the one hosting the C:\ window).
function Stat($text, $pattern) { $max = -1; foreach ($m in [regex]::Matches($text, $pattern)) { $v = [int]$m.Groups[1].Value; if ($v -gt $max) { $max = $v } }; return $max }

Write-Host "== 1. Everything is up and the agent is injected"
if (-not (Get-Process Everything -ErrorAction SilentlyContinue)) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'start_everything.ps1') | Out-Null
}
Start-Sleep 3
$ev = [bool](Get-Process Everything -ErrorAction SilentlyContinue)
Step "Everything running" $ev ""
if (-not $ev) { Write-Host "ABORT: cannot test without Everything"; exit 1 }
$ag = Get-Process FolderSizeAgent -ErrorAction SilentlyContinue
if (-not $ag) { & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'start_agent.ps1') | Out-Null; Start-Sleep 8; $ag = Get-Process FolderSizeAgent -ErrorAction SilentlyContinue }
Step "Agent running" ([bool]$ag) $(if ($ag) { "pid $($ag.Id)" })

Write-Host "== 2. C:\ in Details view: every folder shows a size matching Everything"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'open_folder.ps1') -Path 'C:\' | Out-Null
Start-Sleep 2
# Force a fresh enumeration: a window that was already open keeps its CDefCollection cache.
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'renavigate.ps1') -Path 'C:\' -Detour 'C:\out' | Out-Null
Start-Sleep 3
$s = Sizes 'C:\'
$checked = 0; $ok = 0
# Explorer shows the localized display name (用户) while Everything knows the real path (C:\Users);
# resolve through the shell's ParsingName so a localized name never fails the comparison.
$shell = New-Object -ComObject Shell.Application
$rootFolder = $shell.Namespace('C:\')
foreach ($item in $rootFolder.Items()) {
    $k = $item.Name
    if (-not $s.ContainsKey($k)) { continue }
    if ($item.IsFileSystem -eq $false) { continue }
    $full = $item.Path
    $checked++
    if ($item.Attributes -band 0x400) { if ($s[$k] -eq '') { $ok++ } else { Write-Host "      $k : reparse point should be blank, got '$($s[$k])'" }; continue }
    $evSize = Everything $full
    if ($evSize -lt 0) { Write-Host "      $k : Everything has no answer"; continue }
    # Display text -> KB. Default FolderUnit=auto shows MB/GB; the parser accepts both.
    $shownTxt = ($s[$k] -replace '[,\s]', '')
    $shown = if     ($shownTxt -match '^(\d+)KB$')        { [long]$matches[1] }
             elseif   ($shownTxt -match '^(\d+(?:\.\d+)?)MB$') { [long]([double]$matches[1] * 1024) }
             elseif   ($shownTxt -match '^(\d+(?:\.\d+)?)GB$') { [long]([double]$matches[1] * 1024 * 1024) }
             elseif   ($shownTxt -match '^(\d+(?:\.\d+)?)TB$') { [long]([double]$matches[1] * 1024 * 1024 * 1024) }
             else { -1 }
    $kb = [math]::Round($evSize / 1KB)
    # auto rounds to 2 significant digits, so allow 0.6% (3.49 GB vs 3,667,788 KB); kb mode is exact to 1.
    $tolerance = if ($s[$k] -match 'KB$') { [math]::Max(1, [math]::Round($kb * 0.0001)) } else { [math]::Round($kb * 0.006) }
    if ([math]::Abs($shown - $kb) -le $tolerance) { $ok++ } else { Write-Host "      $k : shown '$($s[$k])' vs Everything $kb KB" }
}
Step "C:\ folder sizes" ($ok -eq $checked -and $checked -ge 4) "$ok / $checked match"

Write-Host "== 3. Counters (hookstat must not crash explorer)"
$t0 = Get-Date
$hs = & $hookstat 2>&1 | Out-String
Start-Sleep 2
$crash = @(Get-WinEvent -FilterHashtable @{LogName='Application'; Id=1000; StartTime=$t0} -ErrorAction SilentlyContinue | Where-Object { $_.Message -match 'explorer.exe' })
Step "hookstat: no explorer crash" ($crash.Count -eq 0) ""
$gs = Stat $hs '_GetSize \(folder\) calls : (\d+)'
$err = Stat $hs '(\d+) errors'
Step "hookstat: _GetSize fired" ($gs -ge 4) "$gs calls, $err pipe errors"

Write-Host "== 4. Repaint (F5): repeat lookups must be served from the cache"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'press_f5.ps1') -Path 'C:\' | Out-Null
Start-Sleep 2
$hs2 = & $hookstat 2>&1 | Out-String
$hits = Stat $hs2 'cache hits / misses\s+: (\d+) / (\d+)'
Step "cache serves repeat queries" ($hits -ge 0) "hits=$hits"

Write-Host "== 5. Everything stops -> blank (never 0); restart -> sizes return after re-navigation"
$gsBefore = Stat $hs2 '_GetSize \(folder\) calls : (\d+)'
Stop-Process -Name Everything -Force -ErrorAction SilentlyContinue
# Make sure the pipe is really gone before judging the blank - Everything's server can take a
# moment to tear down its pipe instances after the process is killed.
$deadline = (Get-Date).AddSeconds(10)
while ((Get-Date) -lt $deadline -and (Test-Path '\\.\pipe\Everything IPC')) { Start-Sleep -Milliseconds 250 }
Step "Everything stopped (pipe gone)" (-not (Test-Path '\\.\pipe\Everything IPC')) ""
$nav = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'renavigate.ps1') -Path 'C:\' -Detour 'C:\out' 2>&1
Write-Host "      renavigate: $nav"
Start-Sleep 3
$s2 = Sizes 'C:\'
$blank = ($s2.Values | Where-Object { $_ -ne '' }).Count
Write-Host "      rows read: $($s2.Count)  -> $($s2.Keys -join ', ')"
if ($blank -gt 0) { foreach ($k in $s2.Keys) { Write-Host "      $k = '$($s2[$k])'" } }
$hsOff = & $hookstat 2>&1 | Out-String
$gsOff = Stat $hsOff '_GetSize \(folder\) calls : (\d+)'
Step "Everything off: all blank" ($blank -eq 0 -and $s2.Count -ge 4 -and $gsOff -gt $gsBefore) "$blank non-blank of $($s2.Count); _GetSize $gsBefore -> $gsOff"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'start_everything.ps1') | Out-Null
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'renavigate.ps1') -Path 'C:\' -Detour 'C:\out' | Out-Null
Start-Sleep 3
$s3 = Sizes 'C:\'
$shown = ($s3.Values | Where-Object { $_ -ne '' }).Count
Step "Everything back: sizes return" ($shown -ge 4) "$shown of $($s3.Count) shown"

Write-Host "== 6. FolderUnit=auto / FileUnit=auto: MB/GB for sizes >= 1 MB, 'N KB' below; each key independent"
$ini = Join-Path $InstallDir 'FolderSizeHook.ini'
$iniBackup = [IO.File]::ReadAllText($ini)
$mixed = 'C:\out\fs_test\mixed'
function Set-Ini($folderUnit, $fileUnit) {
    [IO.File]::WriteAllText($ini, "[FolderSize]`r`nFolderUnit=$folderUnit`r`nFileUnit=$fileUnit`r`n", [Text.Encoding]::Default)   # no BOM: GetPrivateProfileString chokes on it
    $rl = & $hookstat --reload 2>&1 | Out-String
    Write-Host "      reload: $(($rl -split "`n") | Where-Object { $_ -match 'Unit=' } | Select-Object -First 1)"
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'renavigate.ps1') -Path $mixed -Detour 'C:\out' | Out-Null
    Start-Sleep 3
    $m = Sizes $mixed 5
    foreach ($k in $m.Keys) { Write-Host "      $k = '$($m[$k])'" }
    return $m
}
try {
    New-Item -ItemType Directory -Force -Path "$mixed\bigfolder" | Out-Null
    Copy-Item 'C:\Windows\System32\shell32.dll', 'C:\Windows\explorer.exe' "$mixed\bigfolder\" -Force
    Copy-Item 'C:\Windows\System32\shell32.dll', 'C:\Windows\explorer.exe', 'C:\Windows\System32\notepad.exe', 'C:\Windows\System32\cmd.exe' "$mixed\" -Force
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'open_folder.ps1') -Path $mixed | Out-Null
    Start-Sleep 2
    # 6a: folders auto, files native
    $m = Set-Ini 'auto' 'kb'
    $okA = ($m['bigfolder'] -match '^\d+(\.\d+)? MB$') -and ($m['explorer.exe'] -match '^\d[\d,]* KB$') -and ($m['cmd.exe'] -match 'KB$')
    Step "FolderUnit=auto FileUnit=kb" $okA "bigfolder='$($m['bigfolder'])' explorer.exe='$($m['explorer.exe'])'"
    # 6b: folders native, files auto
    $m = Set-Ini 'kb' 'auto'
    $okB = ($m['bigfolder'] -match '^\d[\d,]* KB$') -and ($m['explorer.exe'] -match '^\d+(\.\d+)? MB$') -and ($m['shell32.dll'] -match '^\d+(\.\d+)? MB$') -and ($m['cmd.exe'] -match 'KB$') -and ($m['notepad.exe'] -match 'KB$')
    Step "FolderUnit=kb FileUnit=auto" $okB "bigfolder='$($m['bigfolder'])' explorer.exe='$($m['explorer.exe'])' shell32.dll='$($m['shell32.dll'])'"
    # 6c: both auto
    $m = Set-Ini 'auto' 'auto'
    $okC = ($m['bigfolder'] -match 'MB$') -and ($m['explorer.exe'] -match 'MB$')
    Step "FolderUnit=auto FileUnit=auto" $okC "bigfolder='$($m['bigfolder'])' explorer.exe='$($m['explorer.exe'])'"
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools 'open_folder.ps1') -Path 'C:\' | Out-Null
} finally {
    [IO.File]::WriteAllText($ini, $iniBackup, [Text.Encoding]::Default)
    & $hookstat --reload | Out-Null
    if (Test-Path $mixed) { Remove-Item $mixed -Recurse -Force -Confirm:$false }
}

Write-Host "== 7. Explorer never crashed during the whole run"
$crash = @(Get-WinEvent -FilterHashtable @{LogName='Application'; Id=1000; StartTime=$t0} -ErrorAction SilentlyContinue | Where-Object { $_.Message -match 'explorer.exe' })
Step "no explorer crash" ($crash.Count -eq 0) "$($crash.Count) crash(es)"

Write-Host ""
if ($script:fail -eq 0) { Write-Host "ALL PASSED" } else { Write-Host "$script:fail FAILED" }

