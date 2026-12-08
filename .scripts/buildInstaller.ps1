#requires -Version 7.0
# Windows: Inno Setup installer (.installer/Output/ghostwriterpp-x64-installer.exe).
# macOS: drag-to-Applications disk image (.installer/Output/ghostwriterpp-macos-<arch>.dmg).
param([Alias('h')][switch]$Help, [string]$Architecture)
$ErrorActionPreference = 'Stop'
if ($Help) { Write-Host 'buildInstaller.ps1 [-x64|-arm64]'; return }
. (Join-Path $PSScriptRoot 'scriptHelper.ps1')
Write-Host "--- building $projectName installer... ---"
Set-Location -LiteralPath $repoRoot
$null = getArchitecture @($Architecture)
deleteDir $installerOutput
New-Item -ItemType Directory -Path $installerOutput -Force | Out-Null

if ($IsMacOS) {
    $app = Get-MacAppBundlePath -BuildDirPath (Join-Path $repoRoot 'build-release')
    if (-not (Test-Path -LiteralPath $app)) { throw "Missing app bundle: $app" }
    if (-not (Test-Path -LiteralPath (Join-Path $app 'Contents/Frameworks'))) { throw "App bundle not deployed (run buildUpdater.ps1): $app" }
    $stage = Join-Path ([IO.Path]::GetTempPath()) "ghostwriterpp-dmg-$PID"
    deleteDir $stage
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    try {
        runNativeCommand ditto @($app, (Join-Path $stage (Split-Path -Leaf $app))) 'ditto'
        runNativeCommand ln @('-s', '/Applications', (Join-Path $stage 'Applications')) 'ln'
        $dmg = Join-Path $installerOutput "ghostwriterpp-$platformSuffix.dmg"
        runNativeCommand hdiutil @('create', '-volname', "ghostwriter++ $versionContents", '-srcfolder', $stage, '-fs', 'HFS+', '-format', 'UDZO', '-ov', $dmg) 'hdiutil create'
        Write-Host "Disk image ready: $dmg"
    }
    finally { deleteDir $stage }
    closeOut 3
    return
}

$exePath = Join-Path $repoRoot 'build-release/bin/ghostwriter++.exe'
if (-not (Test-Path -LiteralPath $exePath)) { throw "Missing publish output: $exePath" }
$iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue)?.Source
if (-not $iscc) { $iscc = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe' }
if (-not (Test-Path -LiteralPath $iscc)) { throw "Inno Setup compiler not found: $iscc" }
$iss = Join-Path $repoRoot '.installer/ghostwriterpp.x64.installer.iss'
runNativeCommand $iscc @("/DAppVersion=$versionContents", $iss) 'ISCC x64'
closeOut 3
