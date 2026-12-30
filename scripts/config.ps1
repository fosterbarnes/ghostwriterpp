$projectType = 'Published'
$codenames = $false
# A root file named VERSION would hide the C++ <version> header on Windows.
$versionFile = '.version/version'
$versionPattern = '\d+\.\d+\.\d+-\d+\.\d+'
$projectName = 'ghostwriterpp'
$repoName = 'ghostwriterpp'
$appPublisher = 'fosterbarnes'
$supportedTargets = 'Windows-x64', 'macOS-arm64', 'macOS-x64'
# Releases are Windows only for now. A Mac builds and packs for itself.
if ($IsMacOS) {
    $targets = @{ macOS = (uname -m).Trim() -eq 'arm64' ? 'arm64' : 'x64' }
    $packages = @{ macOS = 'dmg', 'zip' }
    $exeName = 'ghostwriter++'
} else {
    $targets = @{ Windows = 'x64' }
    $packages = @{ Windows = 'installer', 'zip' }
    $exeName = 'ghostwriter++.exe'
}
$appId = '{7E4A1C30-2B5F-4A9D-8E1C-0F3D6A7B2C4D}' # Never change it: updates would install as a second app.
$craftRoot = 'C:\CraftRoot'
