# SPDX-License-Identifier: GPL-3.0-or-later
#requires -Version 7.0
param(
    [Parameter(Position=0)]$Target,
    [Parameter(ValueFromRemainingArguments)][object[]]$More,
    [ValidateSet('dev', 'release', 'asan', 'unity', 'profile', 'clazy', 'dev-disable-deprecated')][string]$Preset = 'release',
    [Alias('c')][switch]$Clean, [Alias('h')][switch]$Help
)
if ($Help) {
    Write-Host @'
build.ps1             Build the release app with its libraries in publish/build/.
build.ps1 -Preset dev Only compile, into build/. Other presets: asan, unity, profile, clazy, dev-disable-deprecated.
Add -Clean to start over.
'@
    return
}
. "$PSScriptRoot/helpers/scriptHelper.ps1"
trap { closeOut $_; break }
. "$PSScriptRoot/helpers/buildHelper.ps1"
$selected = @(selectTargets $PSBoundParameters)
assertBuildTools $selected
syncVersion
Write-Host "=== building $projectName $versionContents ($Preset) ==="
buildPreset -Preset $Preset -Clean:$Clean
if ($Preset -eq 'release') {
    $built = "$repoRoot/$(Get-BuildDirectoryNameForPreset -Preset release)"
    $folder = "$buildFolder/$("$selected".ToLowerInvariant())"
    deleteDir $folder
    if ($IsMacOS) {
        . "$PSScriptRoot/helpers/deployMac.ps1"
        Invoke-MacDeploy -BuildDirPath $built
        New-Item -ItemType Directory -Path $folder -Force | Out-Null
        runNativeCommand ditto @((Get-MacAppBundlePath -BuildDirPath $built), "$folder/ghostwriter++.app") 'App copy'
    } else {
        . "$PSScriptRoot/helpers/deployWindows.ps1"
        deployWindows $built $folder
    }
}
closeOut
