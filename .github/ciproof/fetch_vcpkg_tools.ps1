# Lane proof kit v4.5.3: fetch the tools vcpkg downloads during Configure (ninja, for its compiler
# detection) BEFORE the tree's Configure step, with retries. vcpkg itself gives up at once on a
# failed GitHub release download ("curl operation failed with response code 618 ... Not a
# transient network error, won't retry"), which cost whole jobs (chat-wh runs 46597030536,
# 46612963001). `vcpkg fetch <tool>` uses the same vcpkg.exe, tool version, hash check and tool
# folder as Configure, so Configure then finds the tool in place and downloads nothing.
# After the retries, one fallback: download the same URL to the file name vcpkg named (vcpkg checks
# the hash when it fetches again). This step never fails the job: if the tool is still missing,
# the tree's Configure step tries as before and its own error is the record.
$ErrorActionPreference = 'Continue'
# vcpkg's own copy, even where a system ninja is on PATH (C:\ProgramData\Chocolatey\bin on the
# hosted image): Configure's compiler detection rejected that one in runs 46597030536 and
# 46612963001 and went to download v1.13.2, while a plain `vcpkg fetch ninja` accepted it and
# fetched nothing (run 46623739367). With vcpkg's copy in its tool folder, Configure never needs
# the download, whichever ninja it picks. Set for this step's vcpkg calls only.
$env:VCPKG_FORCE_DOWNLOADED_BINARIES = '1'
$vcpkg = Join-Path $env:VCPKG_ROOT 'vcpkg.exe'
if (-not (Test-Path -LiteralPath $vcpkg)) {
    Write-Host "no vcpkg.exe under VCPKG_ROOT ($env:VCPKG_ROOT); nothing to fetch"
    exit 0
}
$attempts = 4
foreach ($tool in @('ninja')) {
    $done = $false
    $lastOutput = @()
    for ($attempt = 1; $attempt -le $attempts -and -not $done; $attempt++) {
        $lastOutput = @(& $vcpkg fetch $tool 2>&1 | ForEach-Object { "$_" })
        if ($LASTEXITCODE -eq 0) {
            Write-Host "vcpkg fetch ${tool}: $($lastOutput[-1]) (attempt $attempt)"
            $done = $true
        } else {
            Write-Host "vcpkg fetch $tool failed (attempt $attempt of $attempts):"
            $lastOutput | ForEach-Object { Write-Host "  $_" }
            if ($attempt -lt $attempts) { Start-Sleep -Seconds (20 * $attempt) }
        }
    }
    if ($done) { continue }
    $match = $lastOutput | Select-String -Pattern 'Downloading (https://\S+) -> (\S+)' | Select-Object -First 1
    if ($match) {
        $url = $match.Matches[0].Groups[1].Value
        $name = $match.Matches[0].Groups[2].Value
        $downloads = if ($env:VCPKG_DOWNLOADS) { $env:VCPKG_DOWNLOADS } else { Join-Path $env:VCPKG_ROOT 'downloads' }
        $target = Join-Path $downloads $name
        try {
            New-Item -ItemType Directory -Force -Path $downloads | Out-Null
            Invoke-WebRequest -Uri $url -OutFile $target -MaximumRetryCount 4 -RetryIntervalSec 15 -UseBasicParsing
            $lastOutput = @(& $vcpkg fetch $tool 2>&1 | ForEach-Object { "$_" })
            if ($LASTEXITCODE -eq 0) {
                Write-Host "vcpkg fetch ${tool}: $($lastOutput[-1]) (after the kit's own download of $url)"
                continue
            }
            $lastOutput | ForEach-Object { Write-Host "  $_" }
        } catch {
            Write-Host "the kit's own download of $url failed: $($_.Exception.Message)"
        }
    }
    Write-Warning "vcpkg could not fetch $tool; the tree's Configure step will try once more on its own"
}
exit 0
