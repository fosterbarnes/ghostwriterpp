# SPDX-License-Identifier: GPL-3.0-or-later
#requires -Version 7.0
$ErrorActionPreference = 'Stop'

#. "$PSScriptRoot\scriptHelper.ps1"
$repoRoot = Split-Path -Path $PSScriptRoot -Parent
$projectName = 'ghostwriterpp'
$appPublisher = 'fosterbarnes'
$ghRepo = "$appPublisher/$projectName"
$versionFolder = Join-Path $repoRoot '.version'
$version = Join-Path $versionFolder 'version'
$versionTag = Join-Path $versionFolder 'versionTag'
$buildNotes = Join-Path $repoRoot 'buildNotes.txt'
$readme = Join-Path $repoRoot 'README.md'
$publishFolder = Join-Path $repoRoot 'publish'
$installerOutput = Join-Path $repoRoot '.installer/Output'
# Release asset suffix for this host: win64 on Windows, macos-arm64 / macos-x86_64 on macOS.
$macArch = if ($IsMacOS) { (& uname -m).Trim() } else { $null }
$platformSuffix = if ($IsMacOS) { "macos-$macArch" } else { 'win64' }
# macOS: KDE Frameworks are not in Homebrew; Initialize-MacBuildEnvironment builds them here.
$kf6Version = '6.32.0'
$kf6Prefix = if ($env:GW_KF6_PREFIX) { $env:GW_KF6_PREFIX } else { Join-Path $HOME 'kf6' }
$kf6SourceRoot = Join-Path $HOME 'kf6-build/src'
# WezTerm CLI (closeOut kills the script's own pane): wezterm.exe on Windows, wezterm on macOS/Linux.
$weztermExe = (Get-Command ($IsWindows ? 'wezterm.exe' : 'wezterm') -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1)?.Source

$script:GwPresetBuildDirs = @{
    dev                      = 'build'
    release                  = 'build-release'
    asan                     = 'build-asan'
    unity                    = 'build-unity'
    profile                  = 'build-profile'
    clazy                    = 'build-clazy'
    'dev-disable-deprecated' = 'build-disable-deprecated'
}

$noBom = New-Object System.Text.UTF8Encoding $false

function writeFileNoBom {
    param(
        [Parameter(Mandatory)][string]$LiteralPath,
        [Parameter(Mandatory)][string]$Content
    )
    [System.IO.File]::WriteAllText($LiteralPath, $Content, $noBom)
}

function readVerFile {
    param([string]$LiteralPath = $version)
    if (-not (Test-Path -LiteralPath $LiteralPath)) { throw "Version file not found: $LiteralPath" }
    $lines = @(([IO.File]::ReadAllText($LiteralPath) -split '\r?\n' | ForEach-Object { $_.Trim() }))
    while ($lines.Count -lt 3) { $lines += '' }
    if ([string]::IsNullOrWhiteSpace($lines[0])) { throw "Version line 1 is empty: $LiteralPath" }
    $lines
}

function writeVerFile {
    param(
        [Parameter(Mandatory)][string]$SemVer,
        [Parameter(Mandatory)][AllowEmptyString()][string]$Tag,
        [Parameter(Mandatory)][AllowEmptyString()][string]$Build
    )
    writeFileNoBom -LiteralPath $version -Content (($SemVer.Trim(), $Tag.Trim(), $Build.Trim()) -join "`n")
    $script:versionContents = $SemVer.Trim()
    $script:tag = if ($Tag.Trim()) { $Tag.Trim() } elseif (Test-Path -LiteralPath $versionTag) {
        ([IO.File]::ReadAllText($versionTag)).Trim()
    } else { "v$($SemVer.Trim())" }
}

$verLines = readVerFile
$versionContents = $verLines[0]
$versionTagContents = if (Test-Path -LiteralPath $versionTag) { ([IO.File]::ReadAllText($versionTag)).Trim() } else { $verLines[1] }
$tag = if ($versionTagContents) { $versionTagContents } else { "v$versionContents" }

function writeClearedLine {
    param([Parameter(Mandatory)][string]$Text, [Parameter(Mandatory)][int]$PadWidth, [switch]$NoNewline)
    Write-Host "`r$Text$(' ' * [Math]::Max(0, $PadWidth - $Text.Length))" -NoNewline:$NoNewline
}

function closeOut {
    param([int]$Seconds = 5, [switch]$KeepOpen)
    if ($KeepOpen) { return }
    $caller = $MyInvocation.PSCommandPath
    if ([string]::IsNullOrWhiteSpace($caller)) { return }
    $argv = [Environment]::GetCommandLineArgs()
    $fileArg = $null
    for ($i = 0; $i -lt $argv.Length; $i++) {
        if ("$($argv[$i])" -match '^(?i)-File$|^(?i)-f$') {
            if ($i + 1 -lt $argv.Length) { $fileArg = $argv[$i + 1] }
            break
        }
    }
    if ([string]::IsNullOrWhiteSpace($fileArg)) { return }
    try {
        $fileFull = [IO.Path]::GetFullPath($fileArg)
        $callerFull = [IO.Path]::GetFullPath($caller)
    } catch { return }
    if (-not [string]::Equals($fileFull, $callerFull, [StringComparison]::OrdinalIgnoreCase)) { return }
    if ($Seconds -lt 0) { $Seconds = 0 }
    if ($Seconds -gt 0) {
        $pad = "closing after $Seconds seconds..."
        foreach ($n in $Seconds..1) {
            writeClearedLine -Text "closing after $n seconds..." -PadWidth $pad.Length -NoNewline
            Start-Sleep -Seconds 1
        }
        writeClearedLine -Text 'closing...' -PadWidth $pad.Length
    }
    try {
        if ($env:SCRIPT_OWN_PANE -and $env:WEZTERM_PANE -and $weztermExe) {
            & $weztermExe @('cli', 'kill-pane', '--pane-id', $env:WEZTERM_PANE)
        }
    } catch { }
    [Environment]::Exit(0)
}

function runNativeCommand {
    param([Parameter(Mandatory)][string]$FilePath, [Parameter(Mandatory)]$ArgumentList, [Parameter(Mandatory)][string]$Name)
    & $FilePath @ArgumentList
    if ($LASTEXITCODE) { throw "$Name failed (exit $LASTEXITCODE)." }
}

function Invoke-NativeCommand {
    param(
        [Parameter(Mandatory)][string]$What,
        [Parameter(Mandatory)][string]$FilePath,
        [Parameter(Mandatory)][string[]]$ArgumentList,
        [string]$FailureMessage
    )
    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        if ($FailureMessage) { throw $FailureMessage }
        throw "$What failed (exit $LASTEXITCODE): $FilePath $($ArgumentList -join ' ')"
    }
}

function deleteDir {
    param([Parameter(Mandatory)][string]$Path)
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Recurse -Force }
}

function getArchitecture {
    param([string[]]$FlagArgs)
    $found = @()
    foreach ($arg in @($FlagArgs)) {
        if ([string]::IsNullOrWhiteSpace("$arg")) { continue }
        switch -Regex ("$arg".Trim()) {
            '(?i)^(x86|--x86|-x86|--86|-86)$' { throw 'ghostwriter++ release builds are 64-bit only.' }
            '(?i)^(x64|--x64|-x64|--64|-64)$' { $found += 'x64' }
            '(?i)^(arm64|--arm64|-arm64|--arm|-arm)$' { $found += 'arm64' }
            '(?i)^(--help|-h)$' { return 'help' }
            default { throw "Unknown architecture flag: $arg" }
        }
    }
    $unique = @($found | Select-Object -Unique)
    if ($unique.Count -gt 1) { throw "Conflicting architecture flags: $($unique -join ', ')" }
    # Builds are native only: Windows (Craft) is x64; macOS is whatever this Mac is.
    $native = if ($IsMacOS) { if ($macArch -eq 'arm64') { 'arm64' } else { 'x64' } } else { 'x64' }
    if ($unique.Count -eq 1 -and $unique[0] -ne $native) { throw "Only native $native builds are supported on this machine (got $($unique[0]))." }
    if ($unique.Count -eq 1) { return $unique[0] }
    $null
}

function Get-BuildDirectoryNameForPreset {
    param([Parameter(Mandatory)][string]$Preset)
    $dir = $script:GwPresetBuildDirs[$Preset]
    if (-not $dir) { throw "Unknown CMake preset (no build dir mapping): $Preset" }
    return $dir
}

function Get-CMakeProjectRoot {
    param(
        [Parameter(Mandatory)][string]$ScriptsDirectory,
        [string]$RepoRoot = '',
        [switch]$UseWorkingDirectory
    )
    $scriptRepoRoot = (Resolve-Path (Join-Path $ScriptsDirectory '..')).Path

    if ($RepoRoot) {
        return (Resolve-Path -LiteralPath $RepoRoot).Path
    }
    if ($UseWorkingDirectory) {
        $cwd = (Get-Location).Path
        if (-not (Test-Path -LiteralPath (Join-Path $cwd 'CMakeLists.txt'))) {
            throw "-UseWorkingDirectory: not a CMake project root (missing CMakeLists.txt): $cwd"
        }
        return $cwd
    }

    $cwd = (Get-Location).Path
    if (($cwd -ne $scriptRepoRoot) -and
        (Test-Path -LiteralPath (Join-Path $cwd 'CMakeLists.txt')) -and
        (Test-Path -LiteralPath (Join-Path $cwd 'src/CMakeLists.txt'))) {
        Write-Warning @"
Using current directory as repository root: $cwd
(The script file lives under: $scriptRepoRoot - that tree will not be built unless you cd there or pass -RepoRoot.)
"@
        return $cwd
    }

    return $scriptRepoRoot
}

function stagePublishAssets {
    New-Item -ItemType Directory -Path $publishFolder -Force | Out-Null
    # Only replace this platform's assets so Windows and macOS builds can share one release.
    Get-ChildItem -LiteralPath $publishFolder -File -Filter "*_$platformSuffix.*" -ErrorAction SilentlyContinue | Remove-Item -Force
    $buildDir = Join-Path $repoRoot (Get-BuildDirectoryNameForPreset -Preset 'release')
    $installerExt = if ($IsMacOS) { 'dmg' } else { 'exe' }
    $internalZip = Join-Path $buildDir "ghostwriter++_v${versionContents}_$platformSuffix.zip"
    $installerSrc = if ($IsMacOS) { Join-Path $installerOutput "ghostwriterpp-$platformSuffix.dmg" } else { Join-Path $installerOutput 'ghostwriterpp-x64-installer.exe' }
    $portableDest = Join-Path $publishFolder "ghostwriter++Portable_${tag}_$platformSuffix.zip"
    $installerDest = Join-Path $publishFolder "ghostwriter++Installer_${tag}_$platformSuffix.$installerExt"
    if (-not (Test-Path -LiteralPath $internalZip)) { throw "Missing portable zip (run buildUpdater.ps1): $internalZip" }
    if (-not (Test-Path -LiteralPath $installerSrc)) { throw "Missing installer (run buildInstaller.ps1): $installerSrc" }
    Copy-Item -LiteralPath $internalZip -Destination $portableDest -Force
    Copy-Item -LiteralPath $installerSrc -Destination $installerDest -Force
}

function buildAll {
    param([string]$Architecture)
    runNativeCommand -FilePath (Join-Path $PSScriptRoot 'build.ps1') -ArgumentList @{ Preset = 'release' } -Name 'build.ps1'
    runNativeCommand -FilePath (Join-Path $PSScriptRoot 'buildUpdater.ps1') -ArgumentList @() -Name 'buildUpdater.ps1'
    runNativeCommand -FilePath (Join-Path $PSScriptRoot 'buildInstaller.ps1') -ArgumentList @() -Name 'buildInstaller.ps1'
    stagePublishAssets
    runNativeCommand -FilePath (Join-Path $PSScriptRoot 'updateReadme.ps1') -ArgumentList @() -Name 'updateReadme.ps1'
}

# --- macOS ---------------------------------------------------------------------------------

# KF6 frameworks ghostwriter++ needs (src/CMakeLists.txt), in dependency order, with the
# CMake package each one installs (used to skip ones already built).
$script:Kf6Modules = [ordered]@{
    'kconfig'        = 'KF6Config'
    'kcoreaddons'    = 'KF6CoreAddons'
    'kwidgetsaddons' = 'KF6WidgetsAddons'
    'kcodecs'        = 'KF6Codecs'
    'kguiaddons'     = 'KF6GuiAddons'
    'ki18n'          = 'KF6I18n'
    'kcolorscheme'   = 'KF6ColorScheme'
    'kconfigwidgets' = 'KF6ConfigWidgets'
    'karchive'       = 'KF6Archive'
    'breeze-icons'   = 'KF6BreezeIcons'
    'kiconthemes'    = 'KF6IconThemes'
    'kitemviews'     = 'KF6ItemViews'
    'sonnet'         = 'KF6Sonnet'
    'kxmlgui'        = 'KF6XmlGui'
}

function Get-BrewPrefix {
    $brew = (Get-Command brew -ErrorAction SilentlyContinue)?.Source
    if (-not $brew) { throw 'Homebrew not found. Install it from https://brew.sh and re-run.' }
    (& $brew --prefix).Trim()
}

# CMAKE_PREFIX_PATH for configuring against Homebrew Qt + locally built KF6.
function Get-MacCMakePrefixPath { "$kf6Prefix;$(Get-BrewPrefix)" }

function Install-MacBrewDependencies {
    $brewPkgs = @('cmake', 'ninja', 'qtbase', 'qtsvg', 'qttools', 'qtwebengine', 'qtwebchannel', 'extra-cmake-modules', 'gettext', 'hunspell')
    $installed = @(& brew list --formula -1)
    $missing = @($brewPkgs | Where-Object { $_ -notin $installed })
    if ($missing) {
        Write-Host "Installing Homebrew packages: $($missing -join ', ')"
        runNativeCommand brew (@('install') + $missing) 'brew install'
    }
}

function Install-MacKf6 {
    $git = (Get-Command git -ErrorAction SilentlyContinue)?.Source
    if (-not $git) { throw 'git not found (install Xcode Command Line Tools: xcode-select --install).' }
    New-Item -ItemType Directory -Path $kf6SourceRoot -Force | Out-Null
    $prefixPath = Get-MacCMakePrefixPath
    foreach ($module in $script:Kf6Modules.Keys) {
        $pkg = $script:Kf6Modules[$module]
        if (Test-Path -LiteralPath (Join-Path $kf6Prefix "lib/cmake/$pkg/${pkg}Config.cmake")) { continue }
        Write-Host "Building KF6 $module $kf6Version -> $kf6Prefix"
        $src = Join-Path $kf6SourceRoot $module
        if (-not (Test-Path -LiteralPath $src)) {
            runNativeCommand $git @('clone', '-q', '-c', 'advice.detachedHead=false', '--depth', '1', '--branch', "v$kf6Version", "https://invent.kde.org/frameworks/$module.git", $src) "git clone $module"
        }
        $bld = Join-Path $src 'build'
        runNativeCommand cmake @('-S', $src, '-B', $bld, '-G', 'Ninja', '-Wno-dev', '--log-level=WARNING',
            '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_INSTALL_PREFIX=$kf6Prefix", "-DCMAKE_PREFIX_PATH=$prefixPath",
            '-DBUILD_TESTING=OFF', '-DBUILD_PYTHON_BINDINGS=OFF', '-DBUILD_QCH=OFF', '-DBUILD_DESIGNERPLUGIN=OFF',
            '-DUSE_DBUS=OFF', '-DWITH_X11=OFF', '-DWITH_WAYLAND=OFF', '-DAPPLE_SUPPRESS_X11_WARNING=ON',
            # breeze-icons: only its CMake package is needed (kiconthemes), not the icon set itself.
            '-DBINARY_ICONS_RESOURCE=OFF', '-DSKIP_INSTALL_ICONS=ON', '-DWITH_ICON_GENERATION=OFF') "cmake configure $module"
        runNativeCommand cmake @('--build', $bld) "cmake build $module"
        runNativeCommand cmake @('--install', $bld) "cmake install $module"
    }
}

# Homebrew Qt/ECM + KF6 (built from source once into $kf6Prefix, override with GW_KF6_PREFIX).
function Initialize-MacBuildEnvironment {
    $xcodeDir = & xcode-select -p 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $xcodeDir) { throw 'Xcode Command Line Tools missing. Run: xcode-select --install' }
    Install-MacBrewDependencies
    # ki18n needs gettext's msgfmt, which Homebrew keeps keg-only.
    $gettextBin = Join-Path (Get-BrewPrefix) 'opt/gettext/bin'
    if (($env:PATH -split [IO.Path]::PathSeparator) -notcontains $gettextBin) { $env:PATH = "$gettextBin$([IO.Path]::PathSeparator)$env:PATH" }
    Install-MacKf6
    Write-Host "Build environment OK (Homebrew Qt, KF6 $kf6Version in $kf6Prefix)."
}

function Get-MacAppBundlePath {
    param([Parameter(Mandatory)][string]$BuildDirPath)
    Join-Path $BuildDirPath 'bin/ghostwriter++.app'
}

function Test-HasQtOnPath {
    if (-not $env:PATH) { return $false }
    foreach ($p in $env:PATH.Split([IO.Path]::PathSeparator)) {
        if ($p -and (Test-Path (Join-Path $p 'Qt6Core.dll'))) { return $true }
    }
    $false
}

function Ensure-QtRuntimeFromCraft {
    param(
        [Parameter(Mandatory)][string]$ProjectRoot,
        [Parameter(Mandatory)][string]$CraftRoot,
        [switch]$Strict
    )
    if (Test-HasQtOnPath) { return }
    $craftEnv = Join-Path $CraftRoot 'craft\craftenv.ps1'
    if (Test-Path $craftEnv) {
        Write-Host "Sourcing Craft environment: $craftEnv"
        # Same agent-shell variable build.ps1 clears: it breaks Craft's MSVC env dump (JSONDecodeError).
        Remove-Item -Path Env:NoDefaultCurrentDirectoryInExePath -ErrorAction SilentlyContinue
        . $craftEnv
        Set-Location $ProjectRoot
        if (-not (Test-HasQtOnPath)) {
            $msg = 'Qt6Core.dll not on PATH. Source Craft (craftenv.ps1), set QTDIR, or add Qt 6 bin to PATH.'
            if ($Strict) { throw $msg }
            Write-Warning 'Sourced craftenv.ps1 but Qt6Core.dll still not on PATH. The app may fail with missing DLL errors.'
        }
        return
    }
    if ($Strict) {
        throw 'Qt6Core.dll not on PATH. Source Craft (craftenv.ps1), set QTDIR, or add Qt 6 bin to PATH.'
    }
    Write-Warning "Qt6Core.dll not on PATH and craftenv.ps1 not found at $craftEnv. The app may fail with missing DLL errors."
}

function testBuildNotesChanged {
    if (-not (Test-Path -LiteralPath $buildNotes)) { return $false }
    $subject = "$(Get-Content -LiteralPath $buildNotes -TotalCount 1)".Trim()
    $last = (& git -C $repoRoot log -1 --format=%s | Out-String).Trim()
    if ($LASTEXITCODE) { throw "git log failed (exit $LASTEXITCODE)." }
    [bool]$subject -and $subject -ne $last
}

# buildNotes.md entries stamped after the last commit. The file is gitignored, so match
# "## yyyy-MM-dd (~HH:mm)" headings anywhere; that stamp sorts as text.
function getNewBuildNotesEntries {
    $notesMd = "$repoRoot\buildNotes.md"
    if (-not (Test-Path -LiteralPath $notesMd)) { return @() }
    $head = (& git -C $repoRoot log -1 --format=%cd --date=format-local:'%Y-%m-%d (~%H:%M)' | Out-String).Trim()
    if ($LASTEXITCODE) { throw "git log failed (exit $LASTEXITCODE)." }
    $entries = [Collections.Generic.List[string]]::new()
    $inNew = $false
    foreach ($line in [IO.File]::ReadAllLines($notesMd)) {
        if ($line.StartsWith('## ')) {
            $inNew = $line -match '^## (\d{4}-\d{2}-\d{2} \(~\d{2}:\d{2}\))' -and [string]::CompareOrdinal($Matches[1], $head) -gt 0
        } elseif ($line -eq '---') {
            $inNew = $false
        }
        if ($inNew) { $entries.Add($line) }
    }
    @($entries)
}

Set-Location -LiteralPath $repoRoot
