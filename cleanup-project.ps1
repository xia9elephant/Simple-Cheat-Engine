[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'High')]
param(
    [switch]$RemoveHelpers
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$root = [System.IO.Path]::GetFullPath($PSScriptRoot).TrimEnd('\')

function Assert-UnderRoot {
    param([Parameter(Mandatory = $true)][string]$Path)

    $full = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    if ($full.Equals($root, [System.StringComparison]::OrdinalIgnoreCase)) {
        return
    }

    if (-not $full.StartsWith(
            $root + '\',
            [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to operate outside project root: $full"
    }
}

$exeCandidates = @(
    (Join-Path $root 'release\GameValueHelper.exe'),
    (Join-Path $root 'build\Release\GameValueHelper.exe'),
    (Join-Path $root 'build-mingw-static\GameValueHelper.exe'),
    (Join-Path $root 'build\GameValueHelper.exe'),
    (Join-Path $root 'build-step2\GameValueHelper.exe'),
    (Join-Path $root 'GameValueHelper.exe')
)

$sourceExe = $exeCandidates |
    Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
    Select-Object -First 1

if ($null -eq $sourceExe) {
    throw 'Final GameValueHelper.exe was not found. Aborting before deleting anything.'
}

$finalExe = Join-Path $root 'GameValueHelper.exe'

if (-not $sourceExe.Equals(
        $finalExe,
        [System.StringComparison]::OrdinalIgnoreCase)) {

    if ($PSCmdlet.ShouldProcess(
            $finalExe,
            "Copy final EXE from $sourceExe")) {
        Copy-Item -LiteralPath $sourceExe -Destination $finalExe -Force

        $sourceHash = (Get-FileHash -LiteralPath $sourceExe -Algorithm SHA256).Hash
        $finalHash = (Get-FileHash -LiteralPath $finalExe -Algorithm SHA256).Hash
        if ($sourceHash -ne $finalHash) {
            throw 'EXE copy verification failed.'
        }
    }
}

$excludedDirectoryNames = @(
    '.git',
    '.vs',
    '.vscode',
    'release',
    'dist',
    'out',
    'bin',
    'obj',
    'CMakeFiles'
)

function Test-IsExcludedSourcePath {
    param([Parameter(Mandatory = $true)][string]$Path)

    $fullPath = [System.IO.Path]::GetFullPath($Path)
    $relative = $fullPath.Substring($root.Length).TrimStart('\')
    $parts = $relative -split '[\\/]'

    foreach ($part in $parts) {
        if ($excludedDirectoryNames -contains $part) {
            return $true
        }

        if ($part -match '^build($|-)') {
            return $true
        }
    }

    return $false
}

$sourceExtensions = @('.cpp', '.h')
$sourceFiles = Get-ChildItem -LiteralPath $root -Recurse -File -Force |
    Where-Object {
        ($sourceExtensions -contains $_.Extension.ToLowerInvariant()) -and
        -not (Test-IsExcludedSourcePath -Path $_.FullName)
    }

if ($sourceFiles.Count -eq 0) {
    throw 'No .cpp or .h source files were found. Aborting.'
}

$preservedFiles = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)

foreach ($file in $sourceFiles) {
    [void]$preservedFiles.Add($file.FullName)
}

[void]$preservedFiles.Add($finalExe)
[void]$preservedFiles.Add([System.IO.Path]::GetFullPath($PSCommandPath))

if (-not $RemoveHelpers) {
    $gitignorePath = Join-Path $root '.gitignore'
    if (Test-Path -LiteralPath $gitignorePath -PathType Leaf) {
        [void]$preservedFiles.Add(
            [System.IO.Path]::GetFullPath($gitignorePath))
    }
}

$preservedDirectories = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)

foreach ($file in $preservedFiles) {
    $directory = [System.IO.Path]::GetDirectoryName($file)
    while ($directory -and $directory.Length -ge $root.Length) {
        [void]$preservedDirectories.Add($directory)
        if ($directory.Equals($root, [System.StringComparison]::OrdinalIgnoreCase)) {
            break
        }
        $directory = [System.IO.Path]::GetDirectoryName($directory)
    }
}

$allFiles = Get-ChildItem -LiteralPath $root -Recurse -File -Force |
    Sort-Object { $_.FullName.Length } -Descending

foreach ($file in $allFiles) {
    Assert-UnderRoot -Path $file.FullName

    if ($preservedFiles.Contains($file.FullName)) {
        continue
    }

    if ($PSCmdlet.ShouldProcess($file.FullName, 'Delete file')) {
        Remove-Item -LiteralPath $file.FullName -Force
    }
}

$allDirectories = Get-ChildItem -LiteralPath $root -Recurse -Directory -Force |
    Sort-Object { $_.FullName.Length } -Descending

foreach ($directory in $allDirectories) {
    Assert-UnderRoot -Path $directory.FullName

    if ($preservedDirectories.Contains($directory.FullName)) {
        continue
    }

    if ($PSCmdlet.ShouldProcess($directory.FullName, 'Delete directory')) {
        Remove-Item -LiteralPath $directory.FullName -Recurse -Force
    }
}

if ($RemoveHelpers) {
    $gitignorePath = Join-Path $root '.gitignore'
    if (Test-Path -LiteralPath $gitignorePath -PathType Leaf) {
        if ($PSCmdlet.ShouldProcess($gitignorePath, 'Delete helper file')) {
            Remove-Item -LiteralPath $gitignorePath -Force
        }
    }

    if (-not $WhatIfPreference) {
        $escapedScriptPath = $PSCommandPath.Replace("'", "''")
        $arguments = @(
            '-NoProfile',
            '-WindowStyle', 'Hidden',
            '-Command',
            "Start-Sleep -Milliseconds 500; Remove-Item -LiteralPath '$escapedScriptPath' -Force -ErrorAction SilentlyContinue"
        )

        Start-Process -FilePath 'powershell.exe' -ArgumentList $arguments -WindowStyle Hidden
    }
}

Write-Host ''
Write-Host 'Cleanup complete.' -ForegroundColor Green
Write-Host "Project root: $root"
Write-Host "Final EXE:   $finalExe"
if ($RemoveHelpers) {
    Write-Host 'Helper files (.gitignore and this script) were scheduled for removal.'
} else {
    Write-Host 'Preserved .gitignore and this cleanup script.'
    Write-Host 'Use -RemoveHelpers to leave only source files and the final EXE.'
}
