# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Self-test of scripts/check_branding.ps1 against a planted tree.

.DESCRIPTION
    The harness product's name planted in a source comment, its short name with a repository path,
    and the name inside a program's UTF-16 strings must each fail the check; Meta's "Muse Spark 1.3"
    in a UI string and Meta's API terms must pass; a hit in a listed third-party binary passes only
    while its SHA-256 matches. The name planted in the vendored chat UI bundle (its minified main.js
    and a string table) fails, through the changed-files scan and the whole-tree scan. Another
    coding agent's or editor's name in the bundle's display text fails (script, stylesheet, string
    table, whole tree); its lower-case identifiers and the two allowed texts pass; vendor names
    outside the bundle pass. The planted names are assembled from parts so this file passes the
    check itself.
#>
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$gate = Join-Path $PSScriptRoot 'check_branding.ps1'
$shell = (Get-Process -Id $PID).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ("sak-branding-" + [Guid]::NewGuid().ToString('N'))
$product = 'muse' + '-spark' + '-code'
$failures = New-Object System.Collections.Generic.List[string]

function Invoke-Gate([string[]]$Arguments) {
    $output = & $shell -NoProfile -NonInteractive -File $gate -Root $root @Arguments 2>&1 | Out-String
    return [pscustomobject]@{ Code = $LASTEXITCODE; Output = $output }
}
function Expect([string]$Label, [int]$Code, [string[]]$Arguments) {
    $result = Invoke-Gate $Arguments
    if ($result.Code -ne $Code) { $failures.Add("$Label exited $($result.Code), expected $Code`n$($result.Output)") }
    else { Write-Host "ok: $Label (exit $Code)" }
}

try {
    foreach ($dir in 'src', 'resources', 'bin') { New-Item -ItemType Directory -Force -Path (Join-Path $root $dir) | Out-Null }
    $clean = Join-Path $root 'src/clean.cpp'
    [IO.File]::WriteAllText($clean, "// Meta's Muse agents.`r`nconst char* kLabel = `"Muse Spark 1.3`";`r`n// Muse Wonder, model muse-spark-1.3`r`n")
    Expect 'Meta model name in a UI string' 0 @('src/clean.cpp')

    $planted = Join-Path $root 'src/planted.cpp'
    [IO.File]::WriteAllText($planted, "// Taken from $product's retry policy.`r`nint x = 0;`r`n")
    Expect 'product name in a src comment' 1 @('src/planted.cpp')
    [IO.File]::WriteAllText($planted, "// Taken from $($product.ToUpperInvariant().Replace('-', ' ')).`r`n")
    Expect 'product name in capitals with spaces' 1 @('src/planted.cpp')
    [IO.File]::WriteAllText($planted, "// See (" + 'mu' + "se src/shared/retryPolicy.ts).`r`n")
    Expect 'short name with a repository path' 1 @('src/planted.cpp')
    [IO.File]::WriteAllText($planted, "// Muse source code is Meta's.`r`n")
    Expect 'Muse followed by other words' 0 @('src/planted.cpp')

    $json = Join-Path $root 'resources/rows.json'
    [IO.File]::WriteAllText($json, "{`"source`": `"$product capture`"}`r`n")
    Expect 'product name in a JSON source string' 1 @('resources/rows.json')
    Expect 'a file outside the scope is not read' 0 @('bin/none.txt')

    # The vendored chat UI bundle: rcc may store its files compressed inside the program, where the
    # binary scan cannot read them, so the text scan of resources/web/chat is the bundle's gate. Its
    # main.js is one minified line, its string tables are JSON, and Meta's model ids in it stay.
    $bundle = Join-Path $root 'resources/web/chat'
    New-Item -ItemType Directory -Force -Path (Join-Path $bundle 'l10n') | Out-Null
    $bundleScript = Join-Path $bundle 'main.js'
    $cleanScript = 'var a={"muse-spark-1.3":1,"muse-spark-1.2":2},b="Muse Spark 1.3";export{a,b};'
    [IO.File]::WriteAllText($bundleScript, $cleanScript)
    Expect 'Meta model ids in the minified chat UI bundle' 0 @('resources/web/chat/main.js')
    [IO.File]::WriteAllText($bundleScript, "var a=1,t=`"$($product.Replace('-', ''))`";export{a,t};")
    Expect 'product name in the minified chat UI bundle' 1 @('resources/web/chat/main.js')
    $table = Join-Path $bundle 'l10n/ui.de.json'
    [IO.File]::WriteAllText($table, "{`"brand.title`": `"$((Get-Culture).TextInfo.ToTitleCase($product.Replace('-', ' ')))`"}")
    Expect 'product name in a chat UI bundle string table' 1 @('resources/web/chat/l10n/ui.de.json')

    # Another coding agent or editor named in the bundle's display text fails; the minified
    # script's lower-case identifiers and the two allowed texts pass; S.A.K.'s own files may name
    # the vendors it supports.
    $bundleCss = Join-Path $bundle 'main.css'
    [IO.File]::WriteAllText($bundleScript, 'var a={"--vscode-editor-background":1},k=["codex","claude","grok"],p="chatgpt",h="anthropic-workspace-id";export{a,k,p,h};')
    Expect 'agent and vendor identifiers in the minified chat UI bundle' 0 @('resources/web/chat/main.js')
    [IO.File]::WriteAllText($bundleScript, 'var m={insertCode:"Insert at Cursor"};export{m};')
    Expect 'the insert word allowed in main.js' 0 @('resources/web/chat/main.js')
    [IO.File]::WriteAllText($bundleCss, ':root{--ms-font-code:"JetBrains Mono",monospace}')
    Expect 'the code font allowed in main.css' 0 @('resources/web/chat/main.css')
    [IO.File]::WriteAllText($bundleScript, 'var m={continueClaudeItem:"Continue a Claude Code Session"};export{m};')
    Expect 'another agent named in the minified chat UI bundle' 1 @('resources/web/chat/main.js')
    [IO.File]::WriteAllText($bundleScript, 'var m={openIn:"Open in Cursor"};export{m};')
    Expect 'an allowed word outside its allowed text' 1 @('resources/web/chat/main.js')
    [IO.File]::WriteAllText($bundleCss, '.x::after{content:"VS Code"}')
    Expect 'an editor named in the chat UI bundle stylesheet' 1 @('resources/web/chat/main.css')
    [IO.File]::WriteAllText($table, '{"onboardingTips":{"focus":"von ueberall in VS Code"}}')
    Expect 'an editor named in a chat UI bundle string table' 1 @('resources/web/chat/l10n/ui.de.json')
    [IO.File]::WriteAllText($clean, "// OpenAI, Anthropic and Gemini are vendors S.A.K. supports.`r`n")
    Expect 'vendor names outside the bundle are not refused' 0 @('src/clean.cpp')
    [IO.File]::WriteAllText($table, '{"brand.title":"Title"}')
    [IO.File]::WriteAllText($bundleCss, ':root{}')

    # The whole-tree scan (T2, no files given) lists tracked files with git: it must reach the bundle.
    [IO.File]::WriteAllText($bundleScript, $cleanScript)
    & git -C $root init --quiet
    & git -C $root add -- 'resources/web/chat/main.js'
    if ($LASTEXITCODE -ne 0) { throw "git could not stage the bundle fixture in $root" }
    Expect 'whole-tree scan of a clean chat UI bundle' 0 @()
    [IO.File]::WriteAllText($bundleScript, "var a=1;//by $product`n")
    Expect 'whole-tree scan reaches the chat UI bundle' 1 @()
    [IO.File]::WriteAllText($bundleScript, 'var m={x:"from Gemini CLI"};export{m};')
    Expect 'whole-tree scan refuses an agent name in the chat UI bundle' 1 @()

    $program = Join-Path $root 'bin/tool.dll'
    $bytes = [byte[]](@(0, 1, 2, 3) + [Text.Encoding]::Unicode.GetBytes("by $product") + @(0, 0, 9))
    [IO.File]::WriteAllBytes($program, $bytes)
    Expect 'product name in a binary UTF-16 string run' 1 @('-BinaryRoot', (Join-Path $root 'bin'), 'src/clean.cpp')
    $hash = (Get-FileHash -LiteralPath $program -Algorithm SHA256).Hash
    $allow = Join-Path $root 'allow.json'
    [IO.File]::WriteAllText($allow, (@{ binaries = @(@{ file = 'tool.dll'; sha256 = $hash; reason = 'test' }) } | ConvertTo-Json -Depth 4))
    Expect 'a listed third-party binary' 0 @('-BinaryRoot', (Join-Path $root 'bin'), '-AllowlistPath', $allow, 'src/clean.cpp')
    [IO.File]::WriteAllBytes($program, [byte[]]($bytes + @(7)))
    Expect 'a listed binary whose hash changed' 1 @('-BinaryRoot', (Join-Path $root 'bin'), '-AllowlistPath', $allow, 'src/clean.cpp')
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL: $_" }
    exit 1
}
Write-Host 'check_branding self-test passed.'
exit 0
