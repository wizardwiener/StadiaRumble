<#
.SYNOPSIS
  Verifies all extracted StadiaRumble files against SHA256SUMS.txt.
#>
[CmdletBinding()]
param(
    [string]$Root = $PSScriptRoot
)

$ErrorActionPreference = 'Stop'
$sumsPath = Join-Path $Root 'SHA256SUMS.txt'

if (-not (Test-Path $sumsPath)) {
    Write-Host "ERROR: SHA256SUMS.txt not found in $Root" -ForegroundColor Red
    exit 1
}

$lines = Get-Content -Path $sumsPath -Encoding UTF8 | Where-Object { $_.Trim() -ne '' }
$ok = 0
$failed = 0
$missing = 0

foreach ($line in $lines) {
    if ($line -notmatch '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
        Write-Host "SKIP malformed line: $line" -ForegroundColor Yellow
        continue
    }
    $expected = $Matches[1].ToLowerInvariant()
    $rel = $Matches[2].Trim() -replace '/', '\'
    $full = Join-Path $Root $rel
    if (-not (Test-Path $full)) {
        Write-Host "MISSING: $rel" -ForegroundColor Red
        $missing++
        continue
    }
    $actual = (Get-FileHash -Path $full -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -eq $expected) {
        $ok++
    } else {
        Write-Host "MISMATCH: $rel" -ForegroundColor Red
        Write-Host "  expected: $expected" -ForegroundColor DarkGray
        Write-Host "  actual:   $actual" -ForegroundColor DarkGray
        $failed++
    }
}

Write-Host ""
Write-Host "Verified: $ok OK, $failed mismatch, $missing missing" -ForegroundColor $(if ($failed -eq 0 -and $missing -eq 0) { 'Green' } else { 'Red' })
if ($failed -gt 0 -or $missing -gt 0) {
    exit 1
}
exit 0
