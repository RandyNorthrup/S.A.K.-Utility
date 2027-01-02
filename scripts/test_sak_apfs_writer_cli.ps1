# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

param(
    [Parameter(Mandatory = $true)]
    [string]$CliPath,

    [Parameter(Mandatory = $true)]
    [string]$OutputRoot
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

function Fail([string]$Message) {
    throw "sak_apfs_writer_cli self-test failed: $Message"
}

function Read-Report([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        Fail "missing report: $Path"
    }
    return Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
}

function Test-HasProperty {
    param([object]$Object, [string]$Name)
    return @($Object.PSObject.Properties.Name) -contains $Name
}

# Shared assertion for a successful copy-on-write (COW) commit report.
# The COW commit-* reports expose: ok, operation, source_image/target,
# output_image, previous_xid, new_xid, blockers. They intentionally do NOT
# expose payload/read-back hashes, data-block counts or patch ranges (byte
# correctness is proven by the C++ unit tests, and the CLI has no export verb).
function Assert-CommitOk {
    param(
        [object]$Report,
        [string]$Label,
        [string]$OutputImage = ""
    )
    # No silent opt-out: an empty OutputImage would disable the artifact check entirely,
    # so a caller that forgets it fails the assertion instead of weakening it.
    if ([string]::IsNullOrEmpty($OutputImage)) {
        Fail "$Label assertion was called without an output image to verify"
    }
    # "ok" must be a JSON boolean. PowerShell treats the STRING "false" as truthy, so a
    # wrong-typed report would otherwise pass as a success.
    if ($Report.ok -isnot [bool]) {
        Fail "$Label report 'ok' is not a JSON boolean"
    }
    if (-not $Report.ok) {
        Fail "$Label report not ok: $($Report.blockers -join '; ')"
    }
    if (-not (Test-Path -LiteralPath $OutputImage -PathType Leaf)) {
        Fail "$Label did not create output image"
    }
    $hasPrevious = Test-HasProperty $Report "previous_xid"
    $hasNew = Test-HasProperty $Report "new_xid"
    if ($hasPrevious -ne $hasNew) {
        Fail "$Label reported only one of previous_xid/new_xid"
    }
    if ($hasPrevious -and $hasNew) {
        if ([int64]$Report.new_xid -le [int64]$Report.previous_xid) {
            Fail "$Label new_xid ($($Report.new_xid)) did not advance past previous_xid ($($Report.previous_xid))"
        }
    }
}

# Shared assertion for a fail-closed report (negative test).
function Assert-Blocked {
    param(
        [object]$Report,
        [string]$Label,
        [string]$ExpectSubstring = ""
    )
    # No silent opt-out: an empty ExpectSubstring would accept ANY refusal reason.
    if ([string]::IsNullOrEmpty($ExpectSubstring)) {
        Fail "$Label assertion was called without an expected blocker substring"
    }
    if ($Report.ok -isnot [bool]) {
        Fail "$Label report 'ok' is not a JSON boolean"
    }
    if ($Report.ok) {
        Fail "$Label reported ok"
    }
    $blockers = @($Report.blockers)
    if ($blockers.Count -lt 1) {
        Fail "$Label did not report a blocker"
    }
    $text = [string]::Join(" ", $blockers)
    if (-not $text.Contains($ExpectSubstring)) {
        Fail "$Label did not explain guard (blockers: $text)"
    }
}

# Shared assertion for the raw-device target guard. A nonzero exit ALONE proves nothing --
# a usage error, a missing binary or a crash would satisfy it too -- so the refusal text
# must be the guard's own.
function Assert-RawTargetGuardRefused {
    param(
        [string]$Label,
        [string]$Output,
        [int]$ExitCode
    )
    if ($ExitCode -eq 0) {
        Fail "$Label was accepted (exit 0)"
    }
    if (-not $Output.Contains("Refusing raw APFS write")) {
        Fail "$Label did not fail closed through the raw-target guard (exit $ExitCode): $Output"
    }
}

if (-not (Test-Path -LiteralPath $CliPath -PathType Leaf)) {
    Fail "CLI not found: $CliPath"
}

# Bounded retention: a passing run removes its own folder (about 1.3 GB of images) and each run
# first caps the folders earlier failed runs left behind. See scripts/run_folder_retention.ps1.
. (Join-Path $PSScriptRoot "run_folder_retention.ps1")
$runFolderPattern = '^run-[0-9a-f]{32}$'
$null = Limit-RetainedTestRunFolders -OutputRoot $OutputRoot -NamePattern $runFolderPattern
$runRoot = Join-Path $OutputRoot ("run-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $runRoot | Out-Null

# --- Regression (review finding 1): the defense-in-depth OS-disk guard must refuse an
# --- --allow-raw-target aimed at PhysicalDrive0 or an OS volume/device alias (\\.\C:),
# --- not only \\.\PhysicalDriveN. Both must fail closed BEFORE any write, and the refusal
# --- must be the guard's own (see Assert-RawTargetGuardRefused). --confirm-target is
# --- deliberately NOT passed: the guard runs first in main(), so the confirm gate stays
# --- behind it as a second wall and a regression here still cannot format this machine.
# --- These two aim a writer at this PC's own disk, and this CLI has no test hardware guard, so
# --- they run only in CI, where the disk is a runner's. See tests/support/test_hardware_guard.h.
if ($env:SAK_TEST_ALLOW_REAL_HARDWARE -eq '1') {
    $guardOutput = (& $CliPath format-raw --target "\\.\PhysicalDrive0" --size-bytes 67108864 --allow-raw-target 2>&1 | Out-String).Trim()
    Assert-RawTargetGuardRefused -Label "raw OS-disk guard (PhysicalDrive0 target)" -Output $guardOutput -ExitCode $LASTEXITCODE

    $guardOutput = (& $CliPath format-raw --target "\\.\$($env:SystemDrive)" --size-bytes 67108864 --allow-raw-target 2>&1 | Out-String).Trim()
    Assert-RawTargetGuardRefused -Label "raw OS-disk guard (OS volume-alias target \\.\$($env:SystemDrive))" -Output $guardOutput -ExitCode $LASTEXITCODE
} else {
    Write-Host "Skipped the raw OS-disk guard checks: they aim the writer at this PC's own disk. CI only."
}

$sizeBytes = 67108864
$imagePath = Join-Path $runRoot "generated.apfs"
$formatReportPath = Join-Path $runRoot "format-image.json"
$repairImagePath = Join-Path $runRoot "repaired.apfs"
$repairReportPath = Join-Path $runRoot "repair-image.json"
$corruptImagePath = Join-Path $runRoot "corrupt.apfs"
$relabeledImagePath = Join-Path $runRoot "relabeled.apfs"
$relabeledReportPath = Join-Path $runRoot "change-image-volume-label.json"
$payloadPath = Join-Path $runRoot "payload.bin"
$replacementPayloadPath = Join-Path $runRoot "replacement-payload.bin"
$patchPayloadPath = Join-Path $runRoot "patch-payload.bin"
$writtenImagePath = Join-Path $runRoot "written.apfs"
$writeReportPath = Join-Path $runRoot "commit-image-file-write.json"
$replacedImagePath = Join-Path $runRoot "replaced.apfs"
$replaceReportPath = Join-Path $runRoot "commit-image-file-write-replace.json"
$patchedImagePath = Join-Path $runRoot "patched.apfs"
$patchReportPath = Join-Path $runRoot "commit-image-file-patch.json"
$deletedImagePath = Join-Path $runRoot "deleted.apfs"
$deleteReportPath = Join-Path $runRoot "commit-image-file-delete.json"
$directoryImagePath = Join-Path $runRoot "directory-created.apfs"
$directoryCreateReportPath = Join-Path $runRoot "commit-image-directory-create.json"
$directoryFilePayloadPath = Join-Path $runRoot "directory-file-payload.bin"
$directoryFilePatchPayloadPath = Join-Path $runRoot "directory-file-patch-payload.bin"
$directoryFileImagePath = Join-Path $runRoot "directory-file-written.apfs"
$directoryFileWriteReportPath = Join-Path $runRoot "commit-image-directory-child-write.json"
$directoryFilePatchedImagePath = Join-Path $runRoot "directory-file-patched.apfs"
$directoryFilePatchReportPath = Join-Path $runRoot "commit-image-directory-child-patch.json"
$nonEmptyDirectoryDeleteReportPath = Join-Path $runRoot "non-empty-delete-image-directory.json"
$directoryFileDeletedImagePath = Join-Path $runRoot "directory-file-deleted.apfs"
$directoryFileDeleteReportPath = Join-Path $runRoot "commit-image-directory-child-delete.json"
$directoryDeletedImagePath = Join-Path $runRoot "directory-deleted.apfs"
$directoryDeleteReportPath = Join-Path $runRoot "commit-image-directory-delete.json"
$missingDirectoryDeleteReportPath = Join-Path $runRoot "missing-delete-image-directory.json"
$missingDeleteReportPath = Join-Path $runRoot "missing-delete-image-file.json"
$blockedRawWriteReportPath = Join-Path $runRoot "blocked-raw-write.json"
$blockedRawPatchReportPath = Join-Path $runRoot "blocked-raw-patch.json"
$blockedRawDeleteReportPath = Join-Path $runRoot "blocked-raw-delete.json"
$blockedRawDirectoryFileWriteReportPath = Join-Path $runRoot "blocked-raw-directory-file-write.json"
$blockedRawDirectoryFilePatchReportPath = Join-Path $runRoot "blocked-raw-directory-file-patch.json"
$blockedRawDirectoryFileDeleteReportPath = Join-Path $runRoot "blocked-raw-directory-file-delete.json"
$blockedRawDirectoryCreateReportPath = Join-Path $runRoot "blocked-raw-directory-create.json"
$blockedRawDirectoryDeleteReportPath = Join-Path $runRoot "blocked-raw-directory-delete.json"
$blockedRawLabelReportPath = Join-Path $runRoot "blocked-raw-volume-label.json"
$blockedReportPath = Join-Path $runRoot "blocked-raw-repair.json"
$resizeGrowImagePath = Join-Path $runRoot "resize-grown.apfs"
$resizeGrowReportPath = Join-Path $runRoot "commit-image-resize-grow.json"
$resizeShrinkImagePath = Join-Path $runRoot "resize-shrunk.apfs"
$resizeShrinkReportPath = Join-Path $runRoot "commit-image-resize-shrink.json"

$rawGuardSubstring = "Windows raw-device path"

& $CliPath format-image `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --volume-name "SAK CLI APFS" `
    --output-json $formatReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "format-image exited $LASTEXITCODE"
}
$formatReport = Read-Report $formatReportPath
if (-not $formatReport.ok) {
    Fail "format-image report not ok: $($formatReport.blockers -join '; ')"
}
if (-not (Test-Path -LiteralPath $imagePath -PathType Leaf)) {
    Fail "format-image did not create image"
}
if ((Get-Item -LiteralPath $imagePath).Length -ne $sizeBytes) {
    Fail "format-image size mismatch"
}

# --- Image resize must bind --new-size-bytes, not silently reuse the current --size-bytes.
# The pre-fix CLI passed $sizeBytes as BOTH values, so the writer rejected every image resize as
# current -> current. Grow by one APFS block, then shrink back to prove both directions.
$grownSizeBytes = $sizeBytes + 4096
& $CliPath commit-image-resize `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --new-size-bytes $grownSizeBytes `
    --output-image $resizeGrowImagePath `
    --output-json $resizeGrowReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-resize grow exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $resizeGrowReportPath) -Label "commit-image-resize grow" -OutputImage $resizeGrowImagePath
if ((Get-Item -LiteralPath $resizeGrowImagePath).Length -ne $grownSizeBytes) {
    Fail "commit-image-resize grow size mismatch"
}

& $CliPath commit-image-resize `
    --target $resizeGrowImagePath `
    --size-bytes $grownSizeBytes `
    --new-size-bytes $sizeBytes `
    --output-image $resizeShrinkImagePath `
    --output-json $resizeShrinkReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-resize shrink exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $resizeShrinkReportPath) -Label "commit-image-resize shrink" -OutputImage $resizeShrinkImagePath
if ((Get-Item -LiteralPath $resizeShrinkImagePath).Length -ne $sizeBytes) {
    Fail "commit-image-resize shrink size mismatch"
}

# The plain generated container (repairable minimal layout) is retained for the
# repair-image proof below; the write chain runs on a relabeled copy.
$formatImagePath = $imagePath

& $CliPath change-image-volume-label `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --output-image $relabeledImagePath `
    --volume-name "SAK CLI Relabeled" `
    --output-json $relabeledReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "change-image-volume-label exited $LASTEXITCODE"
}
$relabeledReport = Read-Report $relabeledReportPath
if (-not $relabeledReport.ok) {
    Fail "change-image-volume-label report not ok: $($relabeledReport.blockers -join '; ')"
}
if ($relabeledReport.old_volume_name -ne "SAK CLI APFS" -or $relabeledReport.new_volume_name -ne "SAK CLI Relabeled") {
    Fail "change-image-volume-label name report mismatch"
}
if (-not (Test-Path -LiteralPath $relabeledImagePath -PathType Leaf)) {
    Fail "change-image-volume-label did not create output"
}
$imagePath = $relabeledImagePath

# --- COW root-file write (create) ---
[byte[]]$payloadBytes = for ($i = 0; $i -lt 9000; $i++) { [byte]($i % 251) }
[System.IO.File]::WriteAllBytes($payloadPath, $payloadBytes)
& $CliPath commit-image-file-write `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --output-image $writtenImagePath `
    --file-name "cli-proof.bin" `
    --payload-file $payloadPath `
    --output-json $writeReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-file-write exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $writeReportPath) -Label "commit-image-file-write" -OutputImage $writtenImagePath

# --- COW root-file write (create-or-replace: second write replaces) ---
[byte[]]$replacementBytes = for ($i = 0; $i -lt 5123; $i++) { [byte](255 - ($i % 251)) }
[System.IO.File]::WriteAllBytes($replacementPayloadPath, $replacementBytes)
& $CliPath commit-image-file-write `
    --target $writtenImagePath `
    --size-bytes $sizeBytes `
    --output-image $replacedImagePath `
    --file-name "cli-proof.bin" `
    --payload-file $replacementPayloadPath `
    --output-json $replaceReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "replace commit-image-file-write exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $replaceReportPath) -Label "commit-image-file-write (replace)" -OutputImage $replacedImagePath

# --- Negative: case-insensitive name collision is detected (P01-11) ---
# The writer's volume is APFS_INCOMPAT_CASE_INSENSITIVE, so 'Foo' and 'foo' hash
# to the same j_drec key. Inserting 'CaseFold' then 'casefold' must fail closed
# rather than emit a second drec with an identical key (fsroot b-tree corruption).
$caseInsertImagePath = Join-Path $runRoot "case-insert.apfs"
$caseInsertReportPath = Join-Path $runRoot "commit-image-file-insert-case.json"
& $CliPath commit-image-file-insert `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --output-image $caseInsertImagePath `
    --file-name "CaseFold" `
    --payload-file $payloadPath `
    --output-json $caseInsertReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-file-insert (CaseFold) exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $caseInsertReportPath) -Label "commit-image-file-insert (CaseFold)" -OutputImage $caseInsertImagePath

$caseCollisionReportPath = Join-Path $runRoot "commit-image-file-insert-case-collision.json"
& $CliPath commit-image-file-insert `
    --target $caseInsertImagePath `
    --size-bytes $sizeBytes `
    --output-image (Join-Path $runRoot "case-collision.apfs") `
    --file-name "casefold" `
    --payload-file $payloadPath `
    --output-json $caseCollisionReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-image-file-insert accepted a case-insensitive name collision"
}
Assert-Blocked -Report (Read-Report $caseCollisionReportPath) -Label "case-insensitive commit-image-file-insert collision" -ExpectSubstring "already exists"

# --- COW root-file patch (in range) ---
[byte[]]$patchBytes = for ($i = 0; $i -lt 257; $i++) { [byte](65 + ($i % 26)) }
[System.IO.File]::WriteAllBytes($patchPayloadPath, $patchBytes)
& $CliPath commit-image-file-patch `
    --target $replacedImagePath `
    --size-bytes $sizeBytes `
    --output-image $patchedImagePath `
    --file-name "cli-proof.bin" `
    --payload-file $patchPayloadPath `
    --patch-offset-bytes 321 `
    --output-json $patchReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-file-patch exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $patchReportPath) -Label "commit-image-file-patch" -OutputImage $patchedImagePath

# --- Negative: an out-of-range patch offset fails closed (P01-08) ---
# An offset near UINT64_MAX casts to a negative qsizetype and would drive an
# out-of-bounds heap write in applyBytePatch; it must be rejected up front.
$overflowPatchReportPath = Join-Path $runRoot "commit-image-file-patch-overflow.json"
& $CliPath commit-image-file-patch `
    --target $patchedImagePath `
    --size-bytes $sizeBytes `
    --output-image (Join-Path $runRoot "patch-overflow.apfs") `
    --file-name "cli-proof.bin" `
    --payload-file $patchPayloadPath `
    --patch-offset-bytes 18446744073709551615 `
    --output-json $overflowPatchReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-image-file-patch accepted an out-of-range patch offset"
}
Assert-Blocked -Report (Read-Report $overflowPatchReportPath) -Label "overflow commit-image-file-patch" -ExpectSubstring "maximum supported"

# --- COW root-file delete ---
& $CliPath commit-image-file-delete `
    --target $patchedImagePath `
    --size-bytes $sizeBytes `
    --output-image $deletedImagePath `
    --file-name "cli-proof.bin" `
    --output-json $deleteReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-file-delete exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $deleteReportPath) -Label "commit-image-file-delete" -OutputImage $deletedImagePath

# --- COW root-directory create ---
& $CliPath commit-image-directory-create `
    --target $deletedImagePath `
    --size-bytes $sizeBytes `
    --output-image $directoryImagePath `
    --directory-name "Cli Proof Folder" `
    --output-json $directoryCreateReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-directory-create exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $directoryCreateReportPath) -Label "commit-image-directory-create" -OutputImage $directoryImagePath

# --- COW directory-child write ---
[byte[]]$directoryFileBytes = for ($i = 0; $i -lt 1234; $i++) { [byte](33 + ($i % 90)) }
[System.IO.File]::WriteAllBytes($directoryFilePayloadPath, $directoryFileBytes)
& $CliPath commit-image-directory-child-write `
    --target $directoryImagePath `
    --size-bytes $sizeBytes `
    --output-image $directoryFileImagePath `
    --directory-name "Cli Proof Folder" `
    --file-name "child-proof.bin" `
    --payload-file $directoryFilePayloadPath `
    --output-json $directoryFileWriteReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-directory-child-write exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $directoryFileWriteReportPath) -Label "commit-image-directory-child-write" -OutputImage $directoryFileImagePath

# --- COW directory-child patch (commit-image-file-patch with --directory-name) ---
[byte[]]$directoryFilePatchBytes = [System.Text.Encoding]::UTF8.GetBytes("CHILD-PATCH")
[System.IO.File]::WriteAllBytes($directoryFilePatchPayloadPath, $directoryFilePatchBytes)
& $CliPath commit-image-file-patch `
    --target $directoryFileImagePath `
    --size-bytes $sizeBytes `
    --output-image $directoryFilePatchedImagePath `
    --directory-name "Cli Proof Folder" `
    --file-name "child-proof.bin" `
    --payload-file $directoryFilePatchPayloadPath `
    --patch-offset-bytes 128 `
    --output-json $directoryFilePatchReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-file-patch (directory child) exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $directoryFilePatchReportPath) -Label "commit-image-file-patch (directory child)" -OutputImage $directoryFilePatchedImagePath

# --- Negative: delete of a NON-empty directory still fails closed ---
& $CliPath commit-image-directory-delete `
    --target $directoryFilePatchedImagePath `
    --size-bytes $sizeBytes `
    --output-image (Join-Path $runRoot "non-empty-directory-delete.apfs") `
    --directory-name "Cli Proof Folder" `
    --output-json $nonEmptyDirectoryDeleteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-image-directory-delete accepted non-empty directory"
}
Assert-Blocked -Report (Read-Report $nonEmptyDirectoryDeleteReportPath) -Label "non-empty commit-image-directory-delete" -ExpectSubstring "empty"

# --- COW directory-child delete ---
& $CliPath commit-image-directory-child-delete `
    --target $directoryFilePatchedImagePath `
    --size-bytes $sizeBytes `
    --output-image $directoryFileDeletedImagePath `
    --directory-name "Cli Proof Folder" `
    --file-name "child-proof.bin" `
    --output-json $directoryFileDeleteReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-directory-child-delete exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $directoryFileDeleteReportPath) -Label "commit-image-directory-child-delete" -OutputImage $directoryFileDeletedImagePath

# --- COW directory delete (now empty) ---
& $CliPath commit-image-directory-delete `
    --target $directoryFileDeletedImagePath `
    --size-bytes $sizeBytes `
    --output-image $directoryDeletedImagePath `
    --directory-name "Cli Proof Folder" `
    --output-json $directoryDeleteReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "commit-image-directory-delete exited $LASTEXITCODE"
}
Assert-CommitOk -Report (Read-Report $directoryDeleteReportPath) -Label "commit-image-directory-delete" -OutputImage $directoryDeletedImagePath

# --- Negative: delete of a missing directory fails closed ---
& $CliPath commit-image-directory-delete `
    --target $directoryDeletedImagePath `
    --size-bytes $sizeBytes `
    --output-image (Join-Path $runRoot "missing-directory-delete.apfs") `
    --directory-name "Cli Proof Folder" `
    --output-json $missingDirectoryDeleteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-image-directory-delete accepted missing directory"
}
Assert-Blocked -Report (Read-Report $missingDirectoryDeleteReportPath) -Label "missing commit-image-directory-delete" -ExpectSubstring "not found"

# --- Negative: delete of a missing file fails closed ---
& $CliPath commit-image-file-delete `
    --target $directoryDeletedImagePath `
    --size-bytes $sizeBytes `
    --output-image (Join-Path $runRoot "missing-delete.apfs") `
    --file-name "cli-proof.bin" `
    --output-json $missingDeleteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-image-file-delete accepted missing file"
}
Assert-Blocked -Report (Read-Report $missingDeleteReportPath) -Label "missing commit-image-file-delete" -ExpectSubstring "not found"

# --- repair-image: corrupt an object checksum in the plain generated container and repair it ---
Copy-Item -LiteralPath $formatImagePath -Destination $corruptImagePath -Force
$stream = [System.IO.File]::Open($corruptImagePath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)
try {
    $stream.Seek(9 * 4096, [System.IO.SeekOrigin]::Begin) | Out-Null
    $stream.Write(([byte[]](0, 0, 0, 0, 0, 0, 0, 0)), 0, 8)
    $stream.Flush()
} finally {
    $stream.Dispose()
}

& $CliPath repair-image `
    --target $corruptImagePath `
    --size-bytes $sizeBytes `
    --output-image $repairImagePath `
    --output-json $repairReportPath
if ($LASTEXITCODE -ne 0) {
    Fail "repair-image exited $LASTEXITCODE"
}
$repairReport = Read-Report $repairReportPath
if (-not $repairReport.ok) {
    Fail "repair-image report not ok: $($repairReport.blockers -join '; ')"
}
if (-not (Test-Path -LiteralPath $repairImagePath -PathType Leaf)) {
    Fail "repair-image did not create output"
}

# --- Negative: every commit-raw-* mutation refuses a normal (non raw-device) file path ---
# patch / child-write / child-delete validate target existence before the raw
# guard, so those negatives run against images that already contain the target
# file/directory; all raw commits then fail closed with the raw-device guard.
& $CliPath commit-raw-file-write `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --file-name "raw-blocked.bin" `
    --payload-file $payloadPath `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawWriteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-file-write accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawWriteReportPath) -Label "blocked commit-raw-file-write" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-file-patch `
    --target $writtenImagePath `
    --size-bytes $sizeBytes `
    --file-name "cli-proof.bin" `
    --payload-file $patchPayloadPath `
    --patch-offset-bytes 0 `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawPatchReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-file-patch accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawPatchReportPath) -Label "blocked commit-raw-file-patch" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-file-delete `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --file-name "raw-blocked.bin" `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawDeleteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-file-delete accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawDeleteReportPath) -Label "blocked commit-raw-file-delete" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-directory-child-write `
    --target $directoryImagePath `
    --size-bytes $sizeBytes `
    --directory-name "Cli Proof Folder" `
    --file-name "raw-child-blocked.bin" `
    --payload-file $payloadPath `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawDirectoryFileWriteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-directory-child-write accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawDirectoryFileWriteReportPath) -Label "blocked commit-raw-directory-child-write" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-file-patch `
    --target $directoryFileImagePath `
    --size-bytes $sizeBytes `
    --directory-name "Cli Proof Folder" `
    --file-name "child-proof.bin" `
    --payload-file $patchPayloadPath `
    --patch-offset-bytes 0 `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawDirectoryFilePatchReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-file-patch (directory child) accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawDirectoryFilePatchReportPath) -Label "blocked commit-raw-file-patch (directory child)" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-directory-child-delete `
    --target $directoryFileImagePath `
    --size-bytes $sizeBytes `
    --directory-name "Cli Proof Folder" `
    --file-name "child-proof.bin" `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawDirectoryFileDeleteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-directory-child-delete accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawDirectoryFileDeleteReportPath) -Label "blocked commit-raw-directory-child-delete" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-directory-create `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --directory-name "Raw Blocked Folder" `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawDirectoryCreateReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-directory-create accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawDirectoryCreateReportPath) -Label "blocked commit-raw-directory-create" -ExpectSubstring $rawGuardSubstring

& $CliPath commit-raw-directory-delete `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --directory-name "Raw Blocked Folder" `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawDirectoryDeleteReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "commit-raw-directory-delete accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawDirectoryDeleteReportPath) -Label "blocked commit-raw-directory-delete" -ExpectSubstring $rawGuardSubstring

& $CliPath change-raw-volume-label `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --volume-name "Raw Blocked Label" `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedRawLabelReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "change-raw-volume-label accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedRawLabelReportPath) -Label "blocked change-raw-volume-label" -ExpectSubstring $rawGuardSubstring

& $CliPath repair-raw `
    --target $imagePath `
    --size-bytes $sizeBytes `
    --confirm-target `
    --allow-raw-target `
    --output-json $blockedReportPath
if ($LASTEXITCODE -eq 0) {
    Fail "repair-raw accepted a normal file path"
}
Assert-Blocked -Report (Read-Report $blockedReportPath) -Label "blocked repair-raw" -ExpectSubstring $rawGuardSubstring

# --- F-L4-3 (RELEASE_READINESS item 14): the JSON report and an imported container are staged in their
# --- folder held without following a link and published by name. A folder planted as a junction to
# --- another folder receives nothing: QSaveFile and the old remove-then-copy wrote through it.
$linkCanary = Join-Path $runRoot "link-canary"
New-Item -ItemType Directory -Path $linkCanary | Out-Null
$linkCanaryFile = Join-Path $linkCanary "canary.txt"
[System.IO.File]::WriteAllText($linkCanaryFile, "the canary must survive")
$linkedOutput = Join-Path $runRoot "linked-output"
New-Item -ItemType Junction -Path $linkedOutput -Target $linkCanary -ErrorAction Stop | Out-Null
# A failed check keeps the run folder for diagnosis, but never the junction: a junction left in
# test_results makes a later icacls /T (the test PCs' runner) refuse the whole tree.
try {
    function Assert-LinkCanaryUntouched([string]$Label) {
        $entries = @(Get-ChildItem -LiteralPath $linkCanary -Force)
        if ($entries.Count -ne 1 -or $entries[0].Name -ne "canary.txt") {
            Fail "$Label wrote through the junction: $(@($entries | ForEach-Object Name) -join ', ')"
        }
        if ([System.IO.File]::ReadAllText($linkCanaryFile) -ne "the canary must survive") {
            Fail "$Label changed the canary behind the junction"
        }
    }

    $importedImagePath = Join-Path $runRoot "imported.apfs"
    $importReportPath = Join-Path $runRoot "import-image.json"
    & $CliPath import-image --target $imagePath --size-bytes $sizeBytes --output-image $importedImagePath `
        --output-json $importReportPath
    if ($LASTEXITCODE -ne 0) {
        Fail "import-image exited $LASTEXITCODE"
    }
    if (-not (Read-Report $importReportPath).ok) {
        Fail "import-image report not ok"
    }
    if (-not (Test-Path -LiteralPath $importedImagePath -PathType Leaf)) {
        Fail "import-image did not publish its container"
    }

    # Exit 3 is the CLI's "report could not be written" (kExitReportFailed): the command itself ran.
    & $CliPath list-image --target $imagePath --size-bytes $sizeBytes --output-json (Join-Path $linkedOutput "list-image.json")
    if ($LASTEXITCODE -ne 3) {
        Fail "a report through a junctioned folder did not fail as a report write (exit $LASTEXITCODE, expected 3)"
    }
    Assert-LinkCanaryUntouched -Label "list-image --output-json"

    # The refusal must be the publish's own: an argument error exits 2 as well, and proved nothing here once.
    $linkedImport = (& $CliPath import-image --target $imagePath --size-bytes $sizeBytes `
            --output-image (Join-Path $linkedOutput "imported.apfs") `
            --output-json (Join-Path $runRoot "linked-import-image.json") 2>&1 | Out-String)
    if ($LASTEXITCODE -eq 0) {
        Fail "an imported container through a junctioned folder was accepted (exit 0)"
    }
    if (-not $linkedImport.Contains("Unable to write imported container")) {
        Fail "import-image through a junctioned folder failed for another reason: $linkedImport"
    }
    Assert-LinkCanaryUntouched -Label "import-image --output-image"
} finally {
    if (Test-Path -LiteralPath $linkedOutput) {
        [System.IO.Directory]::Delete($linkedOutput)
    }
}

Remove-TestRunFolder -RunFolder $runRoot -OutputRoot $OutputRoot -NamePattern $runFolderPattern
Write-Host "sak_apfs_writer_cli self-test passed; removed its run folder $runRoot"
