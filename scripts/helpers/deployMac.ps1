# SPDX-License-Identifier: GPL-3.0-or-later
# Puts Qt and KDE Frameworks inside the app bundle and signs it for this Mac.
# Every Mach-O file in the bundle (executables, dylibs, plugins).
function Get-MachOFiles([Parameter(Mandatory)][string]$AppPath) {
    Get-ChildItem -LiteralPath $AppPath -Recurse -File | Where-Object {
        $_.LinkType -eq $null -and ((& file -b $_.FullName) -match 'Mach-O')
    }
}

# Load commands of a Mach-O file, excluding its own install ID.
function Get-MachODependencies([Parameter(Mandatory)][string]$Path) {
    $id = @(& otool -D $Path | Select-Object -Skip 1 | ForEach-Object { $_.Trim() })
    & otool -L $Path | Select-Object -Skip 1 | ForEach-Object {
        if ($_ -match '^\s*(.+?) \(compatibility version') { $Matches[1] }
    } | Where-Object { $_ -notin $id }
}

# macdeployqt leaves some binaries (notably QtWebEngineProcess inside QtWebEngineCore.framework)
# linked to Homebrew/KF6 paths. Point those at the bundled copies via @rpath, then fail if any
# external reference remains (the app would only run on this machine).
function Repair-MacBundleLinks([Parameter(Mandatory)][string]$AppPath) {
    Write-Host 'Relinking leftover external references to bundled copies ...'
    $frameworks = Join-Path $AppPath 'Contents/Frameworks'
    $external = @((Get-BrewPrefix), $kf6Prefix)
    $isExternal = { param($dep) foreach ($e in $external) { if ($dep.StartsWith("$e/")) { return $true } }; $false }
    $leaks = @()
    foreach ($f in (Get-MachOFiles -AppPath $AppPath)) {
        $changed = $false
        foreach ($dep in @(Get-MachODependencies $f.FullName | Where-Object { & $isExternal $_ })) {
            $rel = if ($dep -match '/([^/]+\.framework/.+)$') { $Matches[1] } else { Split-Path -Leaf $dep }
            if (-not (Test-Path -LiteralPath (Join-Path $frameworks $rel))) {
                $leaks += "$($f.FullName.Substring($AppPath.Length + 1)) -> $dep (not bundled)"
                continue
            }
            # stderr: "will invalidate the code signature" warnings; the bundle is re-signed below.
            & install_name_tool -change $dep "@rpath/$rel" $f.FullName 2>$null
            if ($LASTEXITCODE) { throw "install_name_tool -change $dep failed for $($f.FullName)" }
            $changed = $true
        }
        if (-not $changed) { continue }
        $rpath = '@loader_path/' + [IO.Path]::GetRelativePath($f.DirectoryName, $frameworks)
        $rpaths = @(& otool -l $f.FullName | Select-String '^\s*path (.+) \(offset' | ForEach-Object { $_.Matches[0].Groups[1].Value })
        $hasRpath = $rpaths | Where-Object { [IO.Path]::GetFullPath(($_ -replace '^@loader_path', $f.DirectoryName)) -eq [IO.Path]::GetFullPath($frameworks + '/') -or
            [IO.Path]::GetFullPath(($_ -replace '^@loader_path', $f.DirectoryName)) -eq [IO.Path]::GetFullPath($frameworks) }
        if (-not $hasRpath) {
            & install_name_tool -add_rpath $rpath $f.FullName 2>$null
            if ($LASTEXITCODE) { throw "install_name_tool -add_rpath failed for $($f.FullName)" }
        }
        Write-Host "  relinked: $($f.FullName.Substring($AppPath.Length + 1))"
    }
    if ($leaks) { throw "Bundle still references external libraries:`n$($leaks -join "`n")" }
}

function Invoke-MacDeploy([Parameter(Mandatory)][string]$BuildDirPath) {
    $app = Get-MacAppBundlePath -BuildDirPath $BuildDirPath
    if (-not (Test-Path -LiteralPath $app)) { throw "App bundle not found: $app (build release first)" }
    $macdeployqt = (Get-Command macdeployqt -ErrorAction SilentlyContinue)?.Source
    if (-not $macdeployqt) { throw 'macdeployqt not found (brew install qtbase).' }
    $kf6Lib = Join-Path $kf6Prefix 'lib'

    # KF6 runtime plugins (Sonnet spell-check backends, ki18n transcript, icon engine) are
    # loaded by path, so macdeployqt cannot discover them; copy them under Contents/PlugIns.
    $plugIns = Join-Path $app 'Contents/PlugIns'
    $kfPluginSrc = Join-Path $kf6Lib 'plugins'
    $extraBinaries = @()
    foreach ($sub in @('kf6', 'kiconthemes6')) {
        $from = Join-Path $kfPluginSrc $sub
        if (-not (Test-Path -LiteralPath $from)) { continue }
        $to = Join-Path $plugIns $sub
        deleteDir $to
        New-Item -ItemType Directory -Path $plugIns -Force | Out-Null
        Copy-Item -LiteralPath $from -Destination $to -Recurse -Force
        $extraBinaries += @(Get-ChildItem -LiteralPath $to -Recurse -File -Include '*.so', '*.dylib' | ForEach-Object FullName)
    }

    Write-Host "Running macdeployqt: $macdeployqt"
    $mdArgs = @($app, "-libpath=$kf6Lib", '-always-overwrite', '-verbose=1')
    $mdArgs += @($extraBinaries | ForEach-Object { "-executable=$_" })
    Invoke-NativeCommand -What 'macdeployqt' -FilePath $macdeployqt -ArgumentList $mdArgs

    Repair-MacBundleLinks -AppPath $app

    # Ad-hoc signature: required for arm64 after macdeployqt rewrites binaries. Not notarized,
    # so first launch from a download needs right-click > Open (or xattr -dr com.apple.quarantine).
    Write-Host 'Signing (ad-hoc) ...'
    Invoke-NativeCommand -What 'codesign' -FilePath codesign -ArgumentList @('--force', '--deep', '--sign', '-', $app)
    Invoke-NativeCommand -What 'codesign verify' -FilePath codesign -ArgumentList @('--verify', '--deep', '--strict', $app)
    Write-Host "App bundle ready: $app"
}
