# SPDX-License-Identifier: GPL-3.0-or-later
#requires -Version 7.0
param(
    [Parameter(Position=0)]$Target,
    [Parameter(ValueFromRemainingArguments)][object[]]$More,
    [switch]$RefreshReadme, [Alias('h')][switch]$Help
)
if ($Help) { Write-Host 'check.ps1  Build with the tests and run them, without opening windows. Add -RefreshReadme to update the download links.'; return }
. "$PSScriptRoot/helpers/scriptHelper.ps1"
trap { closeOut $_; break }
. "$PSScriptRoot/helpers/buildHelper.ps1"
$selected = @(selectTargets $PSBoundParameters)
assertBuildTools $selected
assertVersion
buildPreset -Preset release -Folder build-check -Options '-DBUILD_TESTING=ON'
if ($IsWindows) { Ensure-QtRuntimeFromCraft -ProjectRoot $repoRoot -CraftRoot $craftRoot }
$previous = $env:QT_QPA_PLATFORM
$env:QT_QPA_PLATFORM = 'offscreen'
try { runNativeCommand ctest @('--test-dir', "$repoRoot/build-check", '--output-on-failure') 'Tests' }
finally { $env:QT_QPA_PLATFORM = $previous }
checkDownloadLinks -Refresh:$RefreshReadme
Write-Host "$projectName $versionContents checks complete."
closeOut
