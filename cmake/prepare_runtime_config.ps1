param(
    [Parameter(Mandatory=$true)][string]$SourceDir,
    [Parameter(Mandatory=$true)][string]$PackageDir,
    [Parameter(Mandatory=$true)][string]$SnapshotDir,
    [string]$UserConfigDir,
    [switch]$Verify,
    [switch]$SkipProcessDetection
)
$ErrorActionPreference = 'Stop'
$manifestPath = Join-Path $SnapshotDir 'snapshot.json'
if ($Verify) {
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if (@(Get-ChildItem -LiteralPath $manifest.Source -File -Recurse).Count -ne @($manifest.Files).Count) {
        throw 'The configuration file set changed during packaging. Retry after saving settings.'
    }
    foreach ($entry in $manifest.Files) {
        if (!(Test-Path -LiteralPath $entry.Source) -or
            (Get-FileHash -LiteralPath $entry.Source -Algorithm SHA256).Hash -ne $entry.Hash) {
            throw "Configuration changed during packaging: $($entry.Source). Retry after saving settings."
        }
    }
    exit 0
}
$sourceRoot = [IO.Path]::GetFullPath($SourceDir).TrimEnd('\','/')
$packageRoot = [IO.Path]::GetFullPath($PackageDir).TrimEnd('\','/')
if (!$SkipProcessDetection) {
    $runningRoots = @(Get-Process PUBGAssistant-cpp -ErrorAction SilentlyContinue | ForEach-Object {
        if (!$_.Path) { throw 'Cannot determine the running assistant path.' }
        $dir = [IO.Path]::GetDirectoryName($_.Path)
        if ($dir -eq $packageRoot) { throw 'Close the release application before replacing its executable.' }
        if ($dir.StartsWith($sourceRoot + '\', [StringComparison]::OrdinalIgnoreCase)) { $dir }
    } | Select-Object -Unique)
    if (!$UserConfigDir -and !(Test-Path -LiteralPath (Join-Path $packageRoot 'config/config.json'))) {
        if ($runningRoots.Count -gt 1) { throw 'Multiple assistant copies are running; specify USER_CONFIG_DIR.' }
        if ($runningRoots.Count -eq 1) { $UserConfigDir = Join-Path $runningRoots[0] 'config' }
    }
}
if (!$UserConfigDir) {
    # The published application is the authoritative settings source. An explicit
    # UserConfigDir remains available for one-time migration from older builds.
    if (Test-Path -LiteralPath (Join-Path $packageRoot 'config/config.json')) {
        $UserConfigDir = Join-Path $packageRoot 'config'
    }
}
if (!$UserConfigDir) {
    # Compare only real runtime locations, never build defaults or backups.
    # Ordinary saves (including calibration) write config.json; AI has its own save.
    $latestSave = [DateTime]::MinValue
    foreach ($candidate in @((Join-Path $packageRoot 'config'),
            (Join-Path $sourceRoot '.build/package/release/config'))) {
        $main = Join-Path $candidate 'config.json'
        if (!(Test-Path -LiteralPath $main)) { continue }
        $saved = (Get-Item -LiteralPath $main).LastWriteTimeUtc
        $ai = Join-Path $candidate 'ai_aim_settings.json'
        if ((Test-Path -LiteralPath $ai) -and (Get-Item -LiteralPath $ai).LastWriteTimeUtc -gt $saved) {
            $saved = (Get-Item -LiteralPath $ai).LastWriteTimeUtc
        }
        if ($saved -gt $latestSave) { $latestSave = $saved; $UserConfigDir = $candidate }
    }
    if (!$UserConfigDir) { $UserConfigDir = Join-Path $sourceRoot 'config' }
}
if (!$UserConfigDir -or !(Test-Path -LiteralPath (Join-Path $UserConfigDir 'config.json'))) {
    throw 'The selected user configuration directory has no config.json.'
}
if (Test-Path -LiteralPath $SnapshotDir) { throw 'Snapshot directory must be new.' }
$configSnapshot = Join-Path $SnapshotDir 'config'
New-Item -ItemType Directory -Path $configSnapshot -Force | Out-Null
$records = @()
$userRoot = (Resolve-Path -LiteralPath $UserConfigDir).Path
$files = @(Get-ChildItem -LiteralPath $userRoot -File -Recurse)
foreach ($file in $files) {
    $relative = $file.FullName.Substring($userRoot.Length + 1)
    $target = Join-Path $configSnapshot $relative
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    New-Item -ItemType Directory -Path ([IO.Path]::GetDirectoryName($target)) -Force | Out-Null
    Copy-Item -LiteralPath $file.FullName -Destination $target
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $hash) { throw 'Configuration changed while copying.' }
    $records += [PSCustomObject]@{Source=$file.FullName; Relative=$relative; Hash=$hash}
}
# Verify the entire set again after copying, including changes to earlier files.
foreach ($entry in $records) {
    if ((Get-FileHash -LiteralPath $entry.Source -Algorithm SHA256).Hash -ne $entry.Hash) { throw 'Configuration changed while copying.' }
}
@{ Source=$userRoot; Files=$records } | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $manifestPath -Encoding UTF8
Write-Output "Using user configuration: $userRoot ($($records.Count) files)"
