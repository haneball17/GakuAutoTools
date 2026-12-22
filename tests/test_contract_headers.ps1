#Requires -Version 5.1
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$LoaderIncludeRoot,
    [Parameter(Mandatory)][string]$MotionIncludeRoot,
    [Parameter(Mandatory)][string]$ScreenshotIncludeRoot
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$check = Join-Path $repo 'tools\check_contract_headers.ps1'
$roots = @{
    LoaderIncludeRoot = $LoaderIncludeRoot
    MotionIncludeRoot = $MotionIncludeRoot
    ScreenshotIncludeRoot = $ScreenshotIncludeRoot
}

function Assert-HeaderCheck([hashtable]$Sources, [int]$ExpectedCode, [string]$ExpectedText) {
    $log = & $check @Sources -RequireAll 6>&1 | Out-String
    Write-Host $log
    if ($LASTEXITCODE -ne $ExpectedCode -or -not $log.Contains($ExpectedText)) {
        throw "Expected exit $ExpectedCode and '$ExpectedText', got $LASTEXITCODE."
    }
}

Assert-HeaderCheck $roots 0 '15 checked, 0 sibling group(s) skipped'
foreach ($key in $roots.Keys) {
    $bad = $roots.Clone()
    $bad[$key] = Join-Path $roots[$key] 'nonexistent-checkout'
    Assert-HeaderCheck $bad 1 'include directory not found'
}

$bad = $roots.Clone()
$bad.ScreenshotIncludeRoot = Join-Path $repo 'include'
Assert-HeaderCheck $bad 1 'must be independent'
$empty = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString())
$header = Join-Path $empty 'GakuScreenshot.h'
New-Item -ItemType Directory -Path $empty | Out-Null
try {
    $bad.ScreenshotIncludeRoot = $empty
    Assert-HeaderCheck $bad 1 'MISSING (ScreenshotManager)'
    [IO.File]::WriteAllText($header, '')
    Assert-HeaderCheck $bad 1 'EMPTY: GakuScreenshot.h'
    [IO.File]::WriteAllText($header, 'unexpected contract')
    Assert-HeaderCheck $bad 1 'DRIFT: GakuScreenshot.h'
} finally {
    if (Test-Path -LiteralPath $header) { Remove-Item -LiteralPath $header }
    Remove-Item -LiteralPath $empty
}
Write-Host 'All strict contract checks passed.'
exit 0
