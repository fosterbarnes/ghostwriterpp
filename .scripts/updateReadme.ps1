# SPDX-License-Identifier: GPL-3.0-or-later
# README download hrefs (Windows + macOS) match .version/version (same tag + filenames as pushRelease.ps1 / gh release).
#requires -Version 7.0
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'scriptHelper.ps1')

$repoRoot = Get-CMakeProjectRoot -ScriptsDirectory $PSScriptRoot
Set-Location -LiteralPath $repoRoot

if (-not (Test-Path -LiteralPath $readme)) { throw "README not found: $readme" }

$tagName = "v$versionContents"

# Any Installer/Portable asset link for any platform (win64, macos-arm64, ...): swap the tag in
# both the download path and the file name, keep the platform suffix and extension.
$assetPattern = 'https://github\.com/fosterbarnes/ghostwriterpp/releases/download/[^/]+/ghostwriter\+\+(Installer|Portable)_[^_"\s]+_([A-Za-z0-9-]+\.(?:exe|zip|dmg))'
$base = "https://github.com/fosterbarnes/ghostwriterpp/releases/download/$tagName"

$text = Get-Content -LiteralPath $readme -Raw -Encoding UTF8
$hits = [regex]::Matches($text, $assetPattern)
if ($hits.Count -eq 0) {
    Write-Warning "No matching ghostwriter++ release download URLs found in README.md (patterns unchanged)."
}
else {
    $updated = [regex]::Replace($text, $assetPattern, { param($m) "$base/ghostwriter++$($m.Groups[1].Value)_${tagName}_$($m.Groups[2].Value)" })
    foreach ($h in [regex]::Matches($updated, $assetPattern)) { Write-Host "href: $($h.Value)" -ForegroundColor Yellow }
    writeFileNoBom -LiteralPath $readme -Content $updated.TrimEnd()
}
closeOut 3
