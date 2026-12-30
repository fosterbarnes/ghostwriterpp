# SPDX-License-Identifier: GPL-3.0-or-later
# KDE Frameworks are not in Homebrew. The first build compiles them into $kf6Prefix.
$macArch = (& uname -m).Trim()
$kf6Version = '6.32.0'
$kf6Prefix = if ($env:GW_KF6_PREFIX) { $env:GW_KF6_PREFIX } else { Join-Path $HOME 'kf6' }
$kf6SourceRoot = Join-Path $HOME 'kf6-build/src'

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
