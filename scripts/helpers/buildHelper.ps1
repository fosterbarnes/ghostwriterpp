# SPDX-License-Identifier: GPL-3.0-or-later
# Qt and KDE builds. Windows uses KDE Craft, a Mac uses Homebrew and its own build of KDE Frameworks.
$script:GwPresetBuildDirs = @{
    dev                      = 'build'
    release                  = 'build-release'
    asan                     = 'build-asan'
    unity                    = 'build-unity'
    profile                  = 'build-profile'
    clazy                    = 'build-clazy'
    'dev-disable-deprecated' = 'build-disable-deprecated'
}
if ($IsMacOS) { . "$PSScriptRoot/macBuild.ps1" }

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

function Get-BuildDirectoryNameForPreset {
    param([Parameter(Mandatory)][string]$Preset)
    $dir = $script:GwPresetBuildDirs[$Preset]
    if (-not $dir) { throw "Unknown CMake preset (no build dir mapping): $Preset" }
    return $dir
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

function Remove-PathWithRetry([Parameter(Mandatory)][string]$Path, [switch]$Recurse, [int]$MaxAttempts = 15, [int]$DelayMs = 350) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $last = $null
    for ($i = 1; $i -le $MaxAttempts; $i++) {
        try {
            if (Test-Path -LiteralPath $Path -PathType Leaf) {
                Set-ItemProperty -LiteralPath $Path -Name IsReadOnly -Value $false -ErrorAction SilentlyContinue
            }
            elseif ($Recurse -and (Test-Path -LiteralPath $Path -PathType Container)) {
                Get-ChildItem -LiteralPath $Path -Recurse -Force -ErrorAction SilentlyContinue | ForEach-Object { $_.Attributes = 'Normal' }
            }
            Remove-Item -LiteralPath $Path -Recurse:$Recurse -Force -ErrorAction Stop
            return
        }
        catch {
            $last = $_
            if ($i -lt $MaxAttempts) {
                Write-Warning "Waiting to remove locked path (attempt $i/$MaxAttempts): $Path"
                Start-Sleep -Milliseconds $DelayMs
            }
        }
    }
    throw "Could not remove: $Path. Close IDE/CMake/AV or delete manually. $($last.Exception.Message)"
}

function Repair-StaleCMakeCacheIfNeeded([Parameter(Mandatory)][string]$BuildDirPath, [Parameter(Mandatory)][string]$ExpectedSourceRoot) {
    $cacheFile = Join-Path $BuildDirPath "CMakeCache.txt"
    if (-not (Test-Path -LiteralPath $cacheFile)) { return }
    $compiler = "$(Select-String -LiteralPath $cacheFile -Pattern '^CMAKE_CXX_COMPILER:' | Select-Object -First 1 | ForEach-Object Line)" -replace '^[^=]*='
    if ([IO.Path]::IsPathRooted($compiler) -and !(Test-Path -LiteralPath $compiler)) {
        Write-Host 'The compiler moved. Starting the build over.'
        Remove-PathWithRetry -Path $cacheFile
        Remove-PathWithRetry -Path (Join-Path $BuildDirPath 'CMakeFiles') -Recurse
        return
    }
    $hit = Select-String -LiteralPath $cacheFile -Pattern '^CMAKE_HOME_DIRECTORY:' | Select-Object -First 1
    if (-not $hit) { return }
    $eq = $hit.Line.IndexOf('=')
    if ($eq -lt 0) { return }
    $cachedRaw = $hit.Line.Substring($eq + 1).Trim()
    if ([string]::IsNullOrWhiteSpace($cachedRaw)) { return }
    $expected = [IO.Path]::GetFullPath($ExpectedSourceRoot)
    $cached = [IO.Path]::GetFullPath($cachedRaw)
    if ($cached.Equals($expected, [StringComparison]::OrdinalIgnoreCase)) { return }
    Write-Warning "CMake cache points at other source (cache: $cached, repo: $expected). Removing CMakeCache.txt and CMakeFiles."
    Remove-PathWithRetry -Path $cacheFile
    $cmakeFiles = Join-Path $BuildDirPath "CMakeFiles"
    if (Test-Path -LiteralPath $cmakeFiles) { Remove-PathWithRetry -Path $cmakeFiles -Recurse }
}

function Test-HasWindowsSdkLib {
    if (-not $env:LIB) { return $false }
    foreach ($p in $env:LIB.Split([IO.Path]::PathSeparator)) {
        if ($p -and (Test-Path (Join-Path $p 'kernel32.lib'))) { return $true }
    }
    $false
}

# Craft only looks for Visual Studio 2019 and 2022. A newer one can still have the 2022 compiler that Craft's Qt needs.
function useNewerVisualStudio {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (!(Test-Path -LiteralPath $vswhere) -or (& $vswhere -version '[16,18)' -products * -property installationPath)) { return $false }
    foreach ($folder in & $vswhere -version '[18,' -products * -property installationPath) {
        if (!(Test-Path "$folder\VC\Tools\MSVC\14.4*")) { continue }
        Write-Host "Using the 2022 compiler in $folder"
        # Some agent shells set this, and then the setup file can't find its own tools.
        Remove-Item -Path Env:NoDefaultCurrentDirectoryInExePath -ErrorAction SilentlyContinue
        $lines = & $env:ComSpec /d /c call "$folder\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.4 '>nul' '&&' set
        if ($LASTEXITCODE) { throw "Could not load Visual Studio from $folder." }
        foreach ($line in $lines) { if ($line -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath "Env:$($Matches[1])" -Value $Matches[2] } }
        $env:PATH = "$craftRoot\dev-utils\bin;$craftRoot\bin;$env:PATH"
        $env:CMAKE_PREFIX_PATH = $craftRoot
        return $true
    }
    $false
}

function Initialize-BuildEnvironment([Parameter(Mandatory)][string]$ProjectRoot) {
    if ($IsMacOS) {
        Initialize-MacBuildEnvironment
        Set-Location $ProjectRoot
        return
    }
    if (Test-HasWindowsSdkLib) {
        Write-Host "Build environment OK (kernel32.lib visible on LIB.)"
        return
    }
    if (useNewerVisualStudio) { return }
    $craftEnv = Join-Path $CraftRoot 'craft\craftenv.ps1'
    if (-not (Test-Path $craftEnv)) {
        throw "kernel32.lib not on LIB and craftenv.ps1 missing: $craftEnv`nUse VS Developer PowerShell or -CraftRoot."
    }
    Write-Host "Sourcing Craft environment: $craftEnv"
    # craftenv.ps1 starts with `cls` / Clear-Host, which throws without a console buffer.
    function Clear-Host { }
    # Some agent shells set this; VsDevCmd.bat then cannot run vswhere.exe from its pushd folder, and
    # Craft's env dump gets the error text mixed into its JSON (JSONDecodeError).
    Remove-Item -Path Env:NoDefaultCurrentDirectoryInExePath -ErrorAction SilentlyContinue
    try {
        . $craftEnv
    }
    finally {
        Remove-Item -Path function:Clear-Host -ErrorAction SilentlyContinue
    }
    if (-not (Test-HasWindowsSdkLib)) { throw "After craftenv.ps1, kernel32.lib still not on LIB." }
    Set-Location $ProjectRoot
}

# The app as CMake leaves it, before Qt and the other libraries are put beside it.
function getBuiltApp([string]$Preset) {
    $folder = "$repoRoot/$(Get-BuildDirectoryNameForPreset -Preset $Preset)"
    $IsMacOS ? "$(Get-MacAppBundlePath -BuildDirPath $folder)/Contents/MacOS/$exeName" : "$folder/bin/$exeName"
}

function buildPreset {
    param([Parameter(Mandatory)][string]$Preset, [switch]$Clean, [string[]]$Options, [string]$Folder)
    $buildDirPath = $Folder ? "$repoRoot/$Folder" : "$repoRoot/$(Get-BuildDirectoryNameForPreset -Preset $Preset)"
    if ($Clean) { Remove-PathWithRetry -Path $buildDirPath -Recurse }
    Initialize-BuildEnvironment -ProjectRoot $repoRoot
    if (-not $Clean) { Repair-StaleCMakeCacheIfNeeded -BuildDirPath $buildDirPath -ExpectedSourceRoot $repoRoot }
    $configure = @('--preset', $Preset, '-S', $repoRoot, '-B', $buildDirPath) + $Options
    if ($Clean) { $configure += '--fresh' }
    if ($IsMacOS) { $configure += "-DCMAKE_PREFIX_PATH=$(Get-MacCMakePrefixPath)" }
    runNativeCommand cmake $configure 'CMake configure'
    runNativeCommand cmake @('--build', $buildDirPath) 'CMake build'

    $exe = Join-Path $buildDirPath "bin/$exeName"
    $ico = Join-Path $repoRoot "res/icon/icon.ico"
    $rts = "$PSScriptRoot/applyIcons.rts"
    if ($IsWindows -and
        (Test-Path -LiteralPath $exe) -and (Test-Path -LiteralPath $rts)) {
        $rtc = $null
        foreach ($c in @(
                $env:RTC_EXE
                (Get-Command rtc.exe -ErrorAction SilentlyContinue)?.Source
                (Join-Path ${env:ProgramFiles} "Heaventools\Resource Tuner Console\rtc.exe")
                (Join-Path ${env:ProgramFiles(x86)} "Heaventools\Resource Tuner Console\rtc.exe")
            )) {
            if ($c -and (Test-Path -LiteralPath $c)) { $rtc = (Resolve-Path -LiteralPath $c).Path; break }
        }
        if (-not $rtc) {
            $w = "rtc.exe not found; skipping EXE icon. Set RTC_EXE or install Resource Tuner Console."
            Write-Warning $w
        }
        else {
            if (-not (Test-Path -LiteralPath $ico)) { throw "Icon not found: $ico" }
            $exeR = (Resolve-Path -LiteralPath $exe).Path
            $icoR = (Resolve-Path -LiteralPath $ico).Path
            $rtsR = (Resolve-Path -LiteralPath $rts).Path
            Write-Host "Applying icon: $icoR -> $exeR"
            & $rtc /S /E /F:"$rtsR" /plhd01="$exeR" /plhd02="$icoR"
            if ($LASTEXITCODE -ne 0) { throw "rtc.exe failed ($LASTEXITCODE) /F:`"$rtsR`"" }
        }
    }
}

function assertProjectTools {
    param($architectures)
    if ($IsWindows -and !(Test-HasWindowsSdkLib) -and !(Test-Path -LiteralPath "$craftRoot/craft/craftenv.ps1")) {
        throw "KDE Craft was not found in $craftRoot. Install it or use a Visual Studio developer shell with Qt."
    }
}

function localArchitectures($Selected) {
    foreach ($id in $Selected) {
        if ($id.StartsWith("$(getHostPlatform)-")) { $id.Split('-')[1] }
    }
}

# A private helper may run the same scripts on another OS. It must throw on failure.
function invokeRemoteTargets($Selected, $Action, $Destination) {
    $remote = @($Selected | Where-Object { !$_.StartsWith("$(getHostPlatform)-") })
    if (!$remote.Count) { return }
    $helper = "$scriptsDir/remoteHelper.ps1"
    if (!(Test-Path -LiteralPath $helper -PathType Leaf)) {
        throw "No builder for $($remote -join ' '). Run on the target OS or supply scripts/remoteHelper.ps1."
    }
    $options = @{}
    if ($Destination) { $options.Destination = $Destination }
    & $helper -Action $Action -Targets $remote @options | Out-Host
    if (!$?) { throw "Private builder failed during $Action." }
}

function getInnoSetup {
    $iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue)?.Source ?? "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
    if (-not (Test-Path -LiteralPath $iscc)) { throw 'Inno Setup 6 was not found. Get it from https://jrsoftware.org/isdl.php' }
    $iscc
}

function assertBuildTools {
    param([string[]]$Selected = $configuredTargets, [switch]$Packaging)
    invokeRemoteTargets $Selected ($Packaging ? 'planPack' : 'plan')
    $architectures = @(localArchitectures $Selected)
    if (!$architectures.Count) { return }
    if ($IsMacOS) { Get-Command lipo,codesign -ErrorAction Stop | Out-Null }
    if ($Packaging) {
        if ($IsWindows) {
            if ('installer' -in $packages.Windows) { getInnoSetup | Out-Null }
        }
        elseif ($IsMacOS) {
            if ('zip' -in $packages.macOS) { Get-Command ditto -ErrorAction Stop | Out-Null }
            if ('dmg' -in $packages.macOS) { Get-Command hdiutil -ErrorAction Stop | Out-Null }
        }
        else { Get-Command tar -ErrorAction Stop | Out-Null }
    }
    assertProjectTools $architectures
}

# --- Running the app

# Asks an app to close. Without -Force it waits for a window that stays open, because that is usually
# a question about unsaved work. An app without a window is stopped.
function closeApp {
    param([Diagnostics.Process[]]$Process, [switch]$Force)
    if (-not $Process) { return }
    foreach ($one in $Process) { [void]$one.CloseMainWindow() }
    $Process | Wait-Process -Timeout 5 -ErrorAction SilentlyContinue
    $told = $false
    while (-not $Force -and ($Process | Where-Object { $_.Refresh(); -not $_.HasExited -and $_.MainWindowHandle -ne 0 })) {
        if (-not $told) { Write-Host "Waiting for $($Process[0].ProcessName) to close. It may be asking about unsaved work."; $told = $true }
        Start-Sleep -Milliseconds 200
    }
    $Process | Where-Object { -not $_.HasExited } | Stop-Process -Force
    $Process | Wait-Process -Timeout 10
}

# Waits for r or q, or until $Process stops by itself.
function readAction {
    param([Diagnostics.Process]$Process)
    # Without a console there are no keys to read.
    if ([Console]::IsInputRedirected) { if ($Process) { $Process.WaitForExit() }; return }
    # Forget keys that were pressed during the build.
    while ([Console]::KeyAvailable) { [void][Console]::ReadKey($true) }
    while (-not $Process -or -not $Process.HasExited) {
        if (-not [Console]::KeyAvailable) { Start-Sleep -Milliseconds 50; continue }
        switch ([Console]::ReadKey($true).Key) {
            { $_ -in 'R', 'UpArrow' } { return 'restart' }
            'Q' { return 'quit' }
        }
    }
}

# Builds and runs $App for run.ps1. Any other copy that is open is closed once the build works, and opened again at the end.
function runApp {
    param([Parameter(Mandatory)][string]$App, [Parameter(Mandatory)][scriptblock]$Build, [string[]]$Arguments)
    $App = [IO.Path]::GetFullPath($App)
    $name = [IO.Path]::GetFileNameWithoutExtension($App)
    $reopen = @()
    try {
        do {
            # The build can't replace files that are in use.
            closeApp (Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object Path -eq $App) -Force
            try { & $Build | Out-Host } catch {
                if ([Console]::IsInputRedirected) { throw }
                Write-Host "`n$($_.Exception.Message)" -ForegroundColor Red
                Write-Host "r , up arrow = try again`nq = quit"
                $action = readAction
                continue
            }
            $others = @(Get-Process -Name $name -ErrorAction SilentlyContinue)
            if ($others | Where-Object { -not $_.Path }) { throw "$name is running as administrator. Close it and try again." }
            $reopen = @($reopen + $others.Path | Select-Object -Unique)
            closeApp $others

            $options = @{ FilePath = $App; WorkingDirectory = Split-Path $App; PassThru = $true }
            if ($Arguments) { $options.ArgumentList = $Arguments }
            $process = Start-Process @options
            [void]$process.Handle # Keeps the exit code readable.
            Write-Host "`n=== running $projectName $versionContents ===`nr , up arrow = rebuild and restart`nq = quit"
            $action = readAction $process
            if (-not $action -and $process.ExitCode) { throw "$projectName stopped with code $($process.ExitCode)." }
        } while ($action -eq 'restart')
    } finally {
        closeApp (Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object Path -eq $App) -Force
        foreach ($path in $reopen) { Start-Process -FilePath $path -WorkingDirectory (Split-Path $path) }
    }
}
