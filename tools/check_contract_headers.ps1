#Requires -Version 5.1
# SPDX-License-Identifier: MIT
# NOTE: Keep this script strictly ASCII-only. Windows PowerShell 5.1 parses .ps1
#       files without a BOM using the ANSI code page.
#
# tools/check_contract_headers.ps1 -- verify SHA256 parity of vendored SDK
# contract headers against sibling GakuLoader-API/GakuLoader, GakuMotion, and
# ScreenshotManager checkouts. Use -RequireAll for acceptance runs.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\check_contract_headers.ps1
#
[CmdletBinding()]
param(
    [string]$RepoRoot = '',
    [string]$LoaderIncludeRoot = '',
    [string]$MotionIncludeRoot = '',
    [string]$ScreenshotIncludeRoot = '',
    [switch]$RequireAll
)

$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
    $RepoRoot = Split-Path -Parent $PSScriptRoot
    if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
        $RepoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Definition)
    }
}
$RepoRoot = [IO.Path]::GetFullPath($RepoRoot)

if ([string]::IsNullOrWhiteSpace($LoaderIncludeRoot)) {
    $apiLoader = [IO.Path]::GetFullPath((Join-Path $RepoRoot '..\GakuLoader-API\include'))
    $mainLoader = [IO.Path]::GetFullPath((Join-Path $RepoRoot '..\GakuLoader\main\include'))
    $devLoader = [IO.Path]::GetFullPath((Join-Path $RepoRoot '..\GakuLoader\dev\include'))
    $LoaderIncludeRoot = if (Test-Path -LiteralPath $apiLoader -PathType Container) {
        $apiLoader
    } elseif (Test-Path -LiteralPath $mainLoader -PathType Container) {
        $mainLoader
    } else {
        $devLoader
    }
}
if ([string]::IsNullOrWhiteSpace($MotionIncludeRoot)) {
    $MotionIncludeRoot = [IO.Path]::GetFullPath((Join-Path $RepoRoot '..\GakuMotion\dev\include'))
}
if ([string]::IsNullOrWhiteSpace($ScreenshotIncludeRoot)) {
    $mainShot = [IO.Path]::GetFullPath((Join-Path $RepoRoot '..\ScreenshotManager\main\include'))
    $devShot = [IO.Path]::GetFullPath((Join-Path $RepoRoot '..\ScreenshotManager\dev\include'))
    $ScreenshotIncludeRoot = if (Test-Path -LiteralPath $mainShot -PathType Container) { $mainShot } else { $devShot }
}

$groups = @(
    @{
        Name = 'GakuLoader'
        Root = $LoaderIncludeRoot
        Headers = @(
            'GakuPlugin.h',
            'GakuPluginMetadata.h',
            'GakuLanguage.h',
            'GakuPaths.h',
            'GakuPaths.hpp',
            'GakuLifecycle.h'
        )
    },
    @{
        Name = 'GakuMotion'
        Root = $MotionIncludeRoot
        Headers = @(
            'GakuMotionClock.h',
            'GakuMotionControl.h',
            'GakuMotionControlV1.h',
            'GakuMotionDiagnostics.h',
            'GakuMotionActor.h',
            'GakuMotionSceneNodes.h',
            'GakuPhysicsDiagnostics.h',
            'GakuFaceDiagnostics.h'
        )
    },
    @{
        Name = 'ScreenshotManager'
        Root = $ScreenshotIncludeRoot
        Headers = @(
            'GakuScreenshot.h'
        )
    }
)

Write-Host "GakuAutoTools : $RepoRoot"

$localInclude = Join-Path $RepoRoot 'include'
$failures = 0
$checked = 0
$skipped = 0

function Get-NormalizedHeaderHash([string]$Path) {
    $text = [IO.File]::ReadAllText($Path, [Text.Encoding]::UTF8) -replace "`r`n", "`n"
    $bytes = [Text.Encoding]::UTF8.GetBytes($text)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($bytes)) -replace '-', '')
    } finally {
        $sha.Dispose()
    }
}

foreach ($group in $groups) {
    $name = $group.Name
    $root = $group.Root
    Write-Host ("{0,-17}: {1}" -f $name, $root)
    if (-not (Test-Path -LiteralPath $root -PathType Container)) {
        if ($RequireAll) {
            Write-Host ("  MISSING: {0} include directory not found." -f $name) -ForegroundColor Red
            $failures++
        } else {
            Write-Host ("  SKIP: {0} include directory not found." -f $name) -ForegroundColor Yellow
            $skipped++
        }
        continue
    }

    foreach ($header in $group.Headers) {
        $mine = Join-Path $localInclude $header
        $theirs = Join-Path $root $header
        if (-not (Test-Path -LiteralPath $mine -PathType Leaf)) {
            Write-Host ("  MISSING (GakuAutoTools): include\{0}" -f $header) -ForegroundColor Red
            $failures++
            continue
        }
        if (-not (Test-Path -LiteralPath $theirs -PathType Leaf)) {
            Write-Host ("  MISSING ({0}): {1}" -f $name, $header) -ForegroundColor Red
            $failures++
            continue
        }
        $source = Get-Item -LiteralPath $theirs
        if ($RequireAll -and $source.FullName -eq (Get-Item -LiteralPath $mine).FullName) {
            Write-Host ("  {0} must be independent of the vendored header." -f $theirs) -ForegroundColor Red
            $failures++
            continue
        }
        if ($source.Length -eq 0) {
            Write-Host ("  EMPTY: {0}" -f $header) -ForegroundColor Red
            $failures++
            continue
        }
        $left = Get-NormalizedHeaderHash $mine
        $right = Get-NormalizedHeaderHash $source.FullName
        if ($left -ne $right) {
            Write-Host ("  DRIFT: {0}" -f $header) -ForegroundColor Red
            Write-Host ("    GakuAutoTools include\{0}  {1}" -f $header, $left)
            Write-Host ("    {0} {1}  {2}" -f $name, $header, $right)
            $failures++
            continue
        }
        Write-Host ("  OK: {0} ({1})" -f $header, $left.Substring(0, 16)) -ForegroundColor Green
        $checked++
    }
}

if ($failures -ne 0) {
    Write-Host ("Contract header parity FAILED ({0} failure(s))." -f $failures) -ForegroundColor Red
    exit 1
}

Write-Host ("Contract header parity passed ({0} checked, {1} sibling group(s) skipped)." -f $checked, $skipped)
exit 0
