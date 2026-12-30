param(
    [Parameter(Mandatory=$true)][string]$SourceDir,
    [Parameter(Mandatory=$true)][string]$BuildConfigDir,
    [Parameter(Mandatory=$true)][string]$CMake,
    [switch]$SkipProcessDetection
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $SourceDir).Path.TrimEnd('\','/')
$buildConfig = [IO.Path]::GetFullPath($BuildConfigDir).TrimEnd('\','/')
$releaseConfig = [IO.Path]::GetFullPath((Join-Path $root 'release/config')).TrimEnd('\','/')
if (!$buildConfig.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    $buildConfig.Equals($releaseConfig, [StringComparison]::OrdinalIgnoreCase)) { throw 'Build config must be an internal project directory.' }
if (!$SkipProcessDetection) {
    $buildAppDir = (Split-Path -Parent $buildConfig).TrimEnd('\','/')
    Get-Process PUBGAssistant-cpp -ErrorAction SilentlyContinue | ForEach-Object {
        if (!$_.Path -or [IO.Path]::GetDirectoryName($_.Path).TrimEnd('\','/') -eq $buildAppDir) {
            throw 'Close the internal build application before synchronizing its settings.'
        }
    }
}
$work = Join-Path $root ('temp/refactor/config-sync/' + [Guid]::NewGuid().ToString('N'))
$prepare = Join-Path $PSScriptRoot 'prepare_runtime_config.ps1'
$sourceConfig = Join-Path $root 'release/config'
if (!(Test-Path -LiteralPath (Join-Path $sourceConfig 'config.json'))) { $sourceConfig = Join-Path $root 'config' }
$prepareArgs = @{}
if ($SkipProcessDetection) { $prepareArgs['SkipProcessDetection'] = $true }
& $prepare -SourceDir $root -PackageDir (Join-Path $root 'release') -SnapshotDir (Join-Path $work 'saved') -UserConfigDir $sourceConfig @prepareArgs
if ($LASTEXITCODE) { throw 'Release configuration snapshot failed.' }
$snapshot = (Join-Path $work 'saved/config').TrimEnd('\','/')
& $CMake "-DDEFAULT_CONFIG_DIR=$root/config" "-DRUNTIME_CONFIG_DIR=$snapshot" -P (Join-Path $PSScriptRoot 'seed_runtime_config.cmake')
if ($LASTEXITCODE) { throw 'Missing-default seeding failed.' }
# Validate every JSON before modifying either the source mirror or the build.
Get-ChildItem -LiteralPath $snapshot -Filter *.json -File -Recurse | ForEach-Object {
    $null = Get-Content -LiteralPath $_.FullName -Raw -Encoding UTF8 | ConvertFrom-Json
}
& $prepare -SourceDir $root -PackageDir (Join-Path $root 'release') -SnapshotDir (Join-Path $work 'saved') -Verify
if ($LASTEXITCODE) { throw 'Release configuration changed before synchronization.' }
$prevBuild = Join-Path $work 'previous-build-config'
if (Test-Path -LiteralPath $buildConfig) {
    Copy-Item -LiteralPath $buildConfig -Destination $prevBuild -Recurse
}
$mirror = Join-Path $root 'assets/config'
$prevMirror = Join-Path $work 'previous-assets-config'
if (Test-Path -LiteralPath $mirror) {
    Move-Item -LiteralPath $mirror -Destination $prevMirror
}
$sha256 = [Security.Cryptography.SHA256]::Create()
function Get-Sha256Hex([string]$LiteralPath) {
    $stream = [IO.File]::Open($LiteralPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        return [BitConverter]::ToString($sha256.ComputeHash($stream)).Replace('-', '')
    } finally {
        $stream.Dispose()
    }
}
try {
    Copy-Item -LiteralPath $snapshot -Destination $mirror -Recurse
    New-Item -ItemType Directory -Path $buildConfig -Force | Out-Null
    $expectedRelatives = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    Get-ChildItem -LiteralPath $snapshot -File -Recurse | ForEach-Object {
        $relative = $_.FullName.Substring($snapshot.Length + 1)
        [void]$expectedRelatives.Add($relative)
        $target = Join-Path $buildConfig $relative
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        Copy-Item -LiteralPath $_.FullName -Destination $target -Force
        if ((Get-Sha256Hex $target) -ne (Get-Sha256Hex (Join-Path $mirror $relative))) {
            throw "Configuration synchronization failed: $relative"
        }
    }
    Get-ChildItem -LiteralPath $buildConfig -File -Recurse | ForEach-Object {
        $relative = $_.FullName.Substring($buildConfig.Length + 1)
        if (!$expectedRelatives.Contains($relative)) {
            Remove-Item -LiteralPath $_.FullName -Force
        }
    }
} catch {
    $failure = $_
    if (Test-Path -LiteralPath $mirror) { Remove-Item -LiteralPath $mirror -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath $prevMirror) { Move-Item -LiteralPath $prevMirror -Destination $mirror }
    if (Test-Path -LiteralPath $prevBuild) {
        if (Test-Path -LiteralPath $buildConfig) { Remove-Item -LiteralPath $buildConfig -Recurse -Force -ErrorAction SilentlyContinue }
        Copy-Item -LiteralPath $prevBuild -Destination $buildConfig -Recurse
    }
    throw $failure
} finally {
    $sha256.Dispose()
}
Write-Output "Synchronized release settings to assets/config and internal build; backup: $work"
