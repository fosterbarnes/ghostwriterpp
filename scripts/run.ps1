# SPDX-License-Identifier: GPL-3.0-or-later
#requires -Version 7.0
param([ValidateSet('dev', 'release', 'asan', 'unity', 'profile', 'clazy', 'dev-disable-deprecated')][string]$Preset = 'release', [switch]$DebugLog, [Alias('h')][switch]$Help, [Parameter(ValueFromRemainingArguments)][string[]]$AppArguments)
if ($Help) {
    Write-Host @'
run.ps1 [app arguments]: builds the app and runs it. Add -Preset dev for a debug build.
-DebugLog writes Qt messages to a file and shows them at the end.
r or up arrow rebuilds and restarts, q quits. If the app was already open, that copy is closed once
the build works, and opened again at the end.
'@
    return
}
. "$PSScriptRoot/helpers/scriptHelper.ps1"
trap { closeOut $_; break }
. "$PSScriptRoot/helpers/buildHelper.ps1"
syncVersion
if ($DebugLog) { $AppArguments = @('--debug-log') + $AppArguments }
runApp -App (getBuiltApp $Preset) -Arguments $AppArguments -Build {
    Write-Host "=== building $projectName $versionContents ($Preset) ==="
    buildPreset -Preset $Preset
    if ($IsWindows) { Ensure-QtRuntimeFromCraft -ProjectRoot $repoRoot -CraftRoot $craftRoot }
}
if ($DebugLog) { Get-Content -LiteralPath (Join-Path ([IO.Path]::GetTempPath()) 'ghostwriter++_last_run.log') -Tail 200 }
closeOut -Seconds 0
