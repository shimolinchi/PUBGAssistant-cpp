param([Parameter(Mandatory=$true)][string]$SourceDir,
      [Parameter(Mandatory=$true)][string]$StageDir,
      [Parameter(Mandatory=$true)][string]$BackupDir,
      [switch]$SkipProcessDetection)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $SourceDir).Path.TrimEnd('\','/')
$release = [IO.Path]::GetFullPath((Join-Path $root 'release')).TrimEnd('\','/')
$stage = (Resolve-Path -LiteralPath $StageDir).Path.TrimEnd('\','/')
$backup = [IO.Path]::GetFullPath($BackupDir).TrimEnd('\','/')
if (!$stage.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -or
    !$backup.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -or
    (Test-Path -LiteralPath $backup) -or $stage.Equals($release, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid staging or backup location.' }
function Check-Closed {
    if ($SkipProcessDetection) { return }
    Get-Process PUBGAssistant-cpp -ErrorAction SilentlyContinue | ForEach-Object {
        if (!$_.Path -or [IO.Path]::GetDirectoryName($_.Path).TrimEnd('\','/') -eq $release) { throw 'Close the release application before publishing.' }
    }
}
Check-Closed
New-Item -ItemType Directory -Path $backup -Force | Out-Null
if (Test-Path -LiteralPath $release) {
    Get-ChildItem -LiteralPath $release -Force | ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $backup -Recurse -Force }
    Get-ChildItem -LiteralPath $release -File -Recurse -Force | ForEach-Object {
        $relative = $_.FullName.Substring($release.Length + 1)
        if ((Get-FileHash -LiteralPath $_.FullName).Hash -ne (Get-FileHash -LiteralPath (Join-Path $backup $relative)).Hash) {
            throw "Backup verification failed: $relative"
        }
    }
}
Check-Closed
$updated = [Collections.Generic.List[string]]::new()
try {
    Get-ChildItem -LiteralPath $stage -File -Recurse -Force | ForEach-Object {
        $relative = $_.FullName.Substring($stage.Length + 1)
        $target = Join-Path $release $relative
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        Copy-Item -LiteralPath $_.FullName -Destination $target -Force
        $updated.Add($relative)
        if ((Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash -LiteralPath $_.FullName).Hash) { throw "Publish hash mismatch: $relative" }
    }
} catch {
    $failure = $_
    foreach ($relative in $updated) {
        $target = Join-Path $release $relative
        $old = Join-Path $backup $relative
        if (Test-Path -LiteralPath $old) { Copy-Item -LiteralPath $old -Destination $target -Force }
        else { Remove-Item -LiteralPath $target -Force }
    }
    throw $failure
}
Write-Output "Published verified runtime to $release; backup: $backup"
