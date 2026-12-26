# Regression helper: read the Size column of every open Explorer folder window through UI Automation.
# Works regardless of z-order / occlusion. Compare the values with check_sizes.exe output.
# Usage: .\read_size_column.ps1 [-Path 'C:\']      (omit -Path to list every folder window)
param([string]$Path = '')
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes

function Read-Rows($target, $label) {
    $rowCond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::ListItem)
    $rows = $target.FindAll([System.Windows.Automation.TreeScope]::Descendants, $rowCond)
    Write-Host "== $label  ($($rows.Count) rows)"
    foreach ($row in $rows) {
        $propCond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ClassNameProperty, 'UIProperty')
        $cells = $row.FindAll([System.Windows.Automation.TreeScope]::Descendants, $propCond)
        $vals = @()
        foreach ($c in $cells) {
            $v = ''; $obj = $null
            if ($c.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern, [ref]$obj)) { if ($obj) { $v = $obj.Current.Value } }
            if ($v -eq '') { $v = $c.Current.Name }
            $vals += $v
        }
        $size = if ($vals.Count -ge 4) { $vals[3] } else { '<no size cell>' }
        Write-Host ("  {0,-28} [{1}]" -f $row.Current.Name, $size)
    }
}

$root = [System.Windows.Automation.AutomationElement]::RootElement
$cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ClassNameProperty, 'CabinetWClass')
$wins = $root.FindAll([System.Windows.Automation.TreeScope]::Children, $cond)
$shell = New-Object -ComObject Shell.Application
foreach ($w in $wins) {
    $p = ''
    try { foreach ($sw in $shell.Windows()) { if ($sw.HWND -eq $w.Current.NativeWindowHandle) { $p = $sw.Document.Folder.Self.Path } } } catch {}
    if ($Path -and $p -ne $Path) { continue }
    Read-Rows $w ($(if ($p) { $p } else { "hwnd $($w.Current.NativeWindowHandle) pid $($w.Current.ProcessId)" }))
}
