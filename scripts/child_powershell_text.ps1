# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

# What a child PowerShell printed, as text a test can look for a phrase in. Shared by the script
# tests that run a script in a child pwsh and check the words of its error.
#
# pwsh prints a script's error in its concise view: colour codes, then the message after a
# "     | " gutter, word-wrapped at the console's width. Over ssh that width is 99 columns, so a
# phrase in a long message spans two lines and a plain -match misses it; on a wide desktop console
# the same message fits on one. This drops the colour codes and puts every gutter line back on the
# line before it, one space between, so a message reads the same at any width. Every other line
# stays a line of its own, as the child wrote it, so a test may still match a line from its start.

function ConvertTo-SakChildText {
    param([AllowNull()][AllowEmptyCollection()][object[]]$Output)
    $lines = [System.Collections.Generic.List[string]]::new()
    foreach ($item in @($Output)) {
        foreach ($line in ("$item" -split '\r?\n')) {
            $plain = ($line -replace '\x1b\[[0-9;]*[A-Za-z]', '')
            if ($plain -match '^\s*\|\s?(.*)$' -and $lines.Count -gt 0) {
                $lines[$lines.Count - 1] = $lines[$lines.Count - 1].TrimEnd() + ' ' + $Matches[1].Trim()
            } else {
                $lines.Add($plain)
            }
        }
    }
    return ($lines -join "`n")
}
