param(
    [Parameter(Mandatory=$true)][string]$SourceDir,
    [Parameter(Mandatory=$true)][string]$BuildConfigDir,
    [Parameter(Mandatory=$true)][string]$CMake
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $SourceDir).Path
$buildConfig = [IO.Path]::GetFullPath($BuildConfigDir)
if (!$buildConfig.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    $buildConfig -eq (Join-Path $root 'release/config')) { throw 'Build config must be an internal project directory.' }
Get-Process PUBGAssistant-cpp -ErrorAction SilentlyContinue | ForEach-Object {
    if (!$_.Path -or [IO.Path]::GetDirectoryName($_.Path) -eq (Split-Path -Parent $buildConfig)) {
        throw 'Close the internal build application before synchronizing its settings.'
    }
}
$work = Join-Path $root ('temp/refactor/config-sync/' + [Guid]::NewGuid().ToString('N'))
$prepare = Join-Path $PSScriptRoot 'prepare_runtime_config.ps1'
$sourceConfig = Join-Path $root 'release/config'
if (!(Test-Path -LiteralPath (Join-Path $sourceConfig 'config.json'))) { $sourceConfig = Join-Path $root 'config' }
& $prepare -SourceDir $root -PackageDir (Join-Path $root 'release') -SnapshotDir (Join-Path $work 'saved') -UserConfigDir $sourceConfig
if ($LASTEXITCODE) { throw 'Release configuration snapshot failed.' }
$snapshot = Join-Path $work 'saved/config'
& $CMake "-DDEFAULT_CONFIG_DIR=$root/config" "-DRUNTIME_CONFIG_DIR=$snapshot" -P (Join-Path $PSScriptRoot 'seed_runtime_config.cmake')
if ($LASTEXITCODE) { throw 'Missing-default seeding failed.' }
# Validate every JSON before modifying either the source mirror or the build.
Get-ChildItem -LiteralPath $snapshot -Filter *.json -File -Recurse | ForEach-Object {
    $null = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json
}
& $prepare -SourceDir $root -PackageDir (Join-Path $root 'release') -SnapshotDir (Join-Path $work 'saved') -Verify
if ($LASTEXITCODE) { throw 'Release configuration changed before synchronization.' }
if (Test-Path -LiteralPath $buildConfig) {
    Copy-Item -LiteralPath $buildConfig -Destination (Join-Path $work 'previous-build-config') -Recurse
}
$mirror = Join-Path $root 'assets/config'
if (Test-Path -LiteralPath $mirror) {
    Move-Item -LiteralPath $mirror -Destination (Join-Path $work 'previous-assets-config')
}
Copy-Item -LiteralPath $snapshot -Destination $mirror -Recurse
New-Item -ItemType Directory -Path $buildConfig -Force | Out-Null
Get-ChildItem -LiteralPath $snapshot -File -Recurse | ForEach-Object {
    $relative = $_.FullName.Substring($snapshot.Length + 1)
    $target = Join-Path $buildConfig $relative
    New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
    Copy-Item -LiteralPath $_.FullName -Destination $target -Force
    if ((Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash -LiteralPath (Join-Path $mirror $relative)).Hash) {
        throw "Configuration synchronization failed: $relative"
    }
}
Write-Output "Synchronized release settings to assets/config and internal build; backup: $work"
