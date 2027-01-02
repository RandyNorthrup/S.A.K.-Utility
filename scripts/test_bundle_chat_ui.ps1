# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    bundle_chat_ui.ps1 refuses a zip that is not the pinned one, by name first.

.DESCRIPTION
    The chat UI bundle's pin is its zip's name, byte count and SHA-256 (docs/WEB_HOST_PLAN.md, the
    chat UI bundle (F6)): a hash that changes without a new sak.<n> tag is refused, never re-pinned.
    The real zip is not in the repository, so the planted zips here are refused before the script
    unpacks anything or touches resources/web/chat:
    - a zip under another name (the plain 0.18.2 release name) is refused for its name;
    - a zip under the pinned name with other bytes is refused for its size;
    - the pinned name has the shape sak-chat-ui-<version>-sak.<n>.zip.
    Each case runs the script in a process of its own (-Check, so nothing could be written).
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$script = Join-Path $PSScriptRoot 'bundle_chat_ui.ps1'
$shell = (Get-Process -Id $PID).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ('sak-bundle-chat-ui-' + [Guid]::NewGuid().ToString('N'))
$failures = New-Object System.Collections.Generic.List[string]

function Expect-Refused([string]$Name, [string]$ZipPath, [string]$Contains) {
    $output = & $shell -NoProfile -NonInteractive -File $script -ZipPath $ZipPath -Check 2>&1 | Out-String
    $code = $LASTEXITCODE
    if ($code -eq 0) {
        $failures.Add("${Name}: the script accepted it. Output: $output")
    } elseif (-not $output.Contains($Contains)) {
        $failures.Add("${Name}: refused, but not for '$Contains'. Output: $output")
    } else {
        Write-Host "ok   $Name"
    }
}

$text = [IO.File]::ReadAllText($script)
$pin = [regex]::Match($text, "(?m)^\`$PinnedZipName = '([^']+)'")
if (-not $pin.Success) { throw 'bundle_chat_ui.ps1 pins no $PinnedZipName.' }
$pinnedName = $pin.Groups[1].Value

New-Item -ItemType Directory -Path $root | Out-Null
try {
    if ($pinnedName -notmatch '^sak-chat-ui-\d+\.\d+\.\d+-sak\.\d+\.zip$') {
        $failures.Add("the pinned name '$pinnedName' is not sak-chat-ui-<version>-sak.<n>.zip")
    } else {
        Write-Host "ok   the pinned name has the version and S.A.K.'s tag ($pinnedName)"
    }

    $other = Join-Path $root 'sak-chat-ui-0.18.2.zip'
    [IO.File]::WriteAllBytes($other, [byte[]](1..64))
    Expect-Refused 'a zip under another name' $other 'the pinned zip is'
    Expect-Refused 'a zip under another name is refused for its name' $other "is named 'sak-chat-ui-0.18.2.zip'"

    $named = Join-Path $root $pinnedName
    [IO.File]::WriteAllBytes($named, [byte[]](1..64))
    Expect-Refused 'other bytes under the pinned name' $named 'bytes; the pinned zip is'
}
finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL $_" }
    exit 1
}
Write-Host 'bundle_chat_ui.ps1 pin self-test passed.'
exit 0
