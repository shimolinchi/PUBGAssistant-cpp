param([Parameter(Mandatory=$true)][string]$CMake)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$fixture = Join-Path $project ('.tmp/config-packaging-test-' + [Guid]::NewGuid().ToString('N'))
$prepare = Join-Path $project 'cmake/prepare_runtime_config.ps1'
$seed = Join-Path $project 'cmake/seed_runtime_config.cmake'
$shell = (Get-Process -Id $PID).Path
function Invoke-AllowingStderr([scriptblock]$Command) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $Command
    } finally {
        $ErrorActionPreference = $prev
    }
}
try {
New-Item -ItemType Directory -Path "$fixture/config", "$fixture/release/config", "$fixture/old/config/regions" -Force | Out-Null
[IO.File]::WriteAllText("$fixture/config/config.json", '{"default":true}')
[IO.File]::WriteAllText("$fixture/config/new.json", '{"new":true}')
[IO.File]::WriteAllText("$fixture/release/config/config.json", '{"user":42}')
[IO.File]::WriteAllText("$fixture/old/config/config.json", '{"user":99}')
[IO.File]::WriteAllText("$fixture/old/config/regions/custom.json", '{"calibrated":true}')
& $shell -NoProfile -ExecutionPolicy Bypass -File $prepare -SourceDir $fixture -PackageDir "$fixture/release" -SnapshotDir "$fixture/snapshot1" -SkipProcessDetection
if ($LASTEXITCODE) { throw 'Snapshot failed' }
& $CMake "-DDEFAULT_CONFIG_DIR=$fixture/config" "-DRUNTIME_CONFIG_DIR=$fixture/snapshot1/config" -P $seed
if ($LASTEXITCODE) { throw 'Default seeding failed' }
if ([IO.File]::ReadAllText("$fixture/snapshot1/config/config.json") -ne '{"user":42}' -or
    !(Test-Path -LiteralPath "$fixture/snapshot1/config/new.json")) { throw 'Defaults overwrote user settings or missing files were not added' }
& $shell -NoProfile -ExecutionPolicy Bypass -File $prepare -SourceDir $fixture -PackageDir "$fixture/release" -SnapshotDir "$fixture/snapshot2" -UserConfigDir "$fixture/old/config" -SkipProcessDetection
if ($LASTEXITCODE) { throw 'Explicit migration failed' }
if ([IO.File]::ReadAllText("$fixture/snapshot2/config/config.json") -ne '{"user":99}' -or
    !(Test-Path -LiteralPath "$fixture/snapshot2/config/regions/custom.json")) { throw 'Latest configuration/calibration lost' }
& $shell -NoProfile -ExecutionPolicy Bypass -File $prepare -SourceDir $fixture -PackageDir "$fixture/release" -SnapshotDir "$fixture/snapshot2" -Verify
if ($LASTEXITCODE) { throw 'Stable snapshot verification failed' }
[IO.File]::WriteAllText("$fixture/old/config/config.json", '{"user":100}')
Invoke-AllowingStderr {
    & $shell -NoProfile -ExecutionPolicy Bypass -File $prepare -SourceDir $fixture -PackageDir "$fixture/release" -SnapshotDir "$fixture/snapshot2" -Verify *> "$fixture/expected-change-rejection.log"
}
if (!$LASTEXITCODE) { throw 'Changed source was accepted' }
if ([IO.File]::ReadAllText("$fixture/release/config/config.json") -ne '{"user":42}') { throw 'Snapshot modified existing release' }
New-Item -ItemType Directory -Path "$fixture/.build/package/release/config" -Force | Out-Null
[IO.File]::WriteAllText("$fixture/.build/package/release/config/config.json", '{"last_saved":true}')
(Get-Item -LiteralPath "$fixture/release/config/config.json").LastWriteTimeUtc = [DateTime]::UtcNow.AddDays(-1)
& $shell -NoProfile -ExecutionPolicy Bypass -File $prepare -SourceDir $fixture -PackageDir "$fixture/release" -SnapshotDir "$fixture/snapshot3" -SkipProcessDetection
if ($LASTEXITCODE -or [IO.File]::ReadAllText("$fixture/snapshot3/config/config.json") -ne '{"user":42}') {
    throw 'Published release configuration was not authoritative'
}
# A real build sync must replace stale internal values and mirror release into
# assets, while preserving JSON precision, unknown fields and nested profiles.
[IO.File]::WriteAllText("$fixture/release/config/recoil_settings.json", '{"gun":{"vertical":1.23456789},"unknown":true}')
New-Item -ItemType Directory -Path "$fixture/build/config", "$fixture/assets" -Force | Out-Null
[IO.File]::WriteAllText("$fixture/build/config/recoil_settings.json", '{"stale":true}')
$sync = Join-Path $project 'cmake/sync_release_config.ps1'
& $shell -NoProfile -ExecutionPolicy Bypass -File $sync -SourceDir $fixture -BuildConfigDir "$fixture/build/config" -CMake $CMake -SkipProcessDetection
if ($LASTEXITCODE) { throw 'Build synchronization failed' }
foreach ($relative in @('config.json','recoil_settings.json')) {
    $original = (Get-FileHash -LiteralPath "$fixture/release/config/$relative").Hash
    foreach ($dir in @('assets/config','build/config')) {
        if ((Get-FileHash -LiteralPath "$fixture/$dir/$relative").Hash -ne $original) { throw "Stale build settings: $relative" }
    }
}
if (!(Test-Path -LiteralPath "$fixture/assets/config/new.json")) { throw 'Missing default not seeded into assets mirror' }
[IO.File]::WriteAllText("$fixture/release/config/recoil_settings.json", '{broken')
Invoke-AllowingStderr {
    & $shell -NoProfile -ExecutionPolicy Bypass -File $sync -SourceDir $fixture -BuildConfigDir "$fixture/build/config" -CMake $CMake -SkipProcessDetection *> "$fixture/expected-invalid-rejection.log"
}
if (!$LASTEXITCODE) { throw 'Malformed release settings were accepted' }
if ([IO.File]::ReadAllText("$fixture/assets/config/recoil_settings.json") -ne '{"gun":{"vertical":1.23456789},"unknown":true}') { throw 'Failed sync damaged source mirror' }
$publish = Join-Path $project 'cmake/publish_runtime.ps1'
New-Item -ItemType Directory -Path "$fixture/stage" -Force | Out-Null
foreach ($name in @('a.txt','z.txt')) { [IO.File]::WriteAllText("$fixture/stage/$name", 'old') }
& $shell -NoProfile -ExecutionPolicy Bypass -File $publish -SourceDir $fixture -StageDir "$fixture/stage" -BackupDir "$fixture/backup1" -SkipProcessDetection
if ($LASTEXITCODE) { throw 'Initial runtime publish failed' }
foreach ($name in @('a.txt','z.txt')) { [IO.File]::WriteAllText("$fixture/stage/$name", 'new') }
$locked = [IO.File]::Open("$fixture/release/z.txt", [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
try {
    Invoke-AllowingStderr {
        & $shell -NoProfile -ExecutionPolicy Bypass -File $publish -SourceDir $fixture -StageDir "$fixture/stage" -BackupDir "$fixture/backup2" -SkipProcessDetection *> "$fixture/expected-locked-rejection.log"
    }
    if (!$LASTEXITCODE) { throw 'A locked destination was accepted' }
} finally { $locked.Dispose() }
foreach ($name in @('a.txt','z.txt')) {
    if ([IO.File]::ReadAllText("$fixture/release/$name") -ne 'old') { throw 'Failed publish did not roll back earlier replacements' }
}
& $shell -NoProfile -ExecutionPolicy Bypass -File $publish -SourceDir $fixture -StageDir "$fixture/stage" -BackupDir "$fixture/backup3" -SkipProcessDetection
if ($LASTEXITCODE -or [IO.File]::ReadAllText("$fixture/release/a.txt") -ne 'new' -or
    [IO.File]::ReadAllText("$fixture/backup3/a.txt") -ne 'old') { throw 'Publish recovery lost data' }
Write-Output 'PASS: release authority, synchronization, invalid JSON rejection, verified backup, locked-file rollback and recovery'
} finally {
    if (Test-Path -LiteralPath $fixture) {
        Remove-Item -LiteralPath $fixture -Recurse -Force -ErrorAction SilentlyContinue
    }
}
exit 0
