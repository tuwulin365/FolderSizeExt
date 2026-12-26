# Starts the installed FolderSizeAgent through Task Scheduler so that it is NOT a child of this
# PowerShell (see start_via_task.ps1 for why that matters in a Job-contained terminal).
param([string]$InstallDir = 'D:\Program Files\FolderSizeExt', [string]$TaskName = 'FolderSizeExtTest')
$ErrorActionPreference = 'Continue'
& (Join-Path $PSScriptRoot 'start_via_task.ps1') -Exe (Join-Path $InstallDir 'FolderSizeAgent.exe') -TaskName $TaskName -ProcessName 'FolderSizeAgent'
