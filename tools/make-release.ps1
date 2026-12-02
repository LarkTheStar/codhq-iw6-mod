<#
.SYNOPSIS
    Packages a built CodHQ IW6 client into the files a release publishes.

.DESCRIPTION
    Produces, in -OutDir:
      * iw6x-codhq.zip      the client as it is installed: iw6x/iw6x.exe and iw6x/data/**
      * iw6x.json            the in-client updater manifest: [[name, size, sha1], ...]
      * iw6x-manifest.json   the setup utility manifest: [["iw6x/<name>", size, sha1], ...]
      * release.json         version, zip size and SHA-256 for the utility's pin
    The zip has a top-level file next to iw6x/ on purpose: the utility strips a single
    wrapper folder, and the client has to land in iw6x/ rather than in the game folder.
#>
[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Data = '',
    [string]$Version = '',
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build/bin/x64/Release/iw6x.exe' }
if (-not $Data) { $Data = Join-Path $root 'data' }
if (-not $OutDir) { $OutDir = Join-Path $root 'artifacts' }
if (-not $Version) {
    $Version = (& git -C $root describe --tags --always --dirty) -join ''
    if (-not $Version) { throw 'No version given and git could not describe the tree.' }
}

if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "The client executable was not found at $Exe. Build it first." }
if (-not (Test-Path -LiteralPath $Data -PathType Container)) { throw "The client data folder was not found at $Data." }

# Absolute from here on: entry names are sliced out of FullName, so a relative OutDir
# would leave part of the working path in every name.
$OutDir = [IO.Path]::GetFullPath($OutDir)
$Exe = [IO.Path]::GetFullPath($Exe)
$Data = [IO.Path]::GetFullPath($Data)
$stage = [IO.Path]::GetFullPath((Join-Path $OutDir 'stage'))
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
$clientDir = Join-Path $stage 'iw6x'
$null = New-Item -ItemType Directory -Path $clientDir -Force

Copy-Item -LiteralPath $Exe -Destination (Join-Path $clientDir 'iw6x.exe') -Force
Copy-Item -LiteralPath $Data -Destination (Join-Path $clientDir 'data') -Recurse -Force
$clientDir = [IO.Path]::GetFullPath($clientDir)
Set-Content -LiteralPath (Join-Path $stage 'iw6x-release.txt') -Value "CodHQ IW6 $Version" -Encoding UTF8

function Get-Sha1([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA1).Hash.ToLowerInvariant()
}
function Get-Sha256([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

# Paths are relative to iw6x/ (the folder the client runs from), with '/' separators.
$files = @(Get-ChildItem -LiteralPath $clientDir -Recurse -File | Sort-Object FullName)
$updater = foreach ($file in $files) {
    $name = $file.FullName.Substring($clientDir.Length + 1) -replace '\\', '/'
    , @($name, [int64]$file.Length, (Get-Sha1 $file.FullName))
}
$utility = foreach ($file in $files) {
    $name = 'iw6x/' + ($file.FullName.Substring($clientDir.Length + 1) -replace '\\', '/')
    , @($name, [int64]$file.Length, (Get-Sha1 $file.FullName))
}

$zipPath = [IO.Path]::GetFullPath((Join-Path $OutDir 'iw6x-codhq.zip'))
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
# Entries are written by hand so their names use '/' rather than the '\' that
# CreateFromDirectory writes on Windows; every tool that reads the zip expects a path.
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zipStream = [IO.File]::Open($zipPath, [IO.FileMode]::Create)
$archive = New-Object System.IO.Compression.ZipArchive($zipStream, [IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in @(Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName)) {
        $name = $file.FullName.Substring($stage.Length + 1) -replace '\\', '/'
        $entry = $archive.CreateEntry($name, [IO.Compression.CompressionLevel]::Optimal)
        $entryStream = $entry.Open()
        try {
            $reader = [IO.File]::OpenRead($file.FullName)
            try { $reader.CopyTo($entryStream) } finally { $reader.Dispose() }
        } finally { $entryStream.Dispose() }
    }
} finally {
    $archive.Dispose()
    $zipStream.Dispose()
}

# Written without a BOM: the client's JSON parser rejects one.
$utf8 = New-Object System.Text.UTF8Encoding $false
$updaterJson = ConvertTo-Json -InputObject @($updater) -Compress -Depth 4
$utilityJson = ConvertTo-Json -InputObject @($utility) -Compress -Depth 4
[IO.File]::WriteAllText((Join-Path $OutDir 'iw6x.json'), $updaterJson, $utf8)
[IO.File]::WriteAllText((Join-Path $OutDir 'iw6x-manifest.json'), $utilityJson, $utf8)

$release = [pscustomobject]@{
    version        = $Version
    zip            = 'iw6x-codhq.zip'
    size           = [int64](Get-Item -LiteralPath $zipPath).Length
    sha256         = (Get-Sha256 $zipPath)
    entries        = @($utility).Count
    generatedAtUtc = (Get-Date).ToUniversalTime().ToString('o')
}
$releaseJson = ConvertTo-Json -InputObject $release -Depth 4
[IO.File]::WriteAllText((Join-Path $OutDir 'release.json'), $releaseJson, $utf8)

Remove-Item -LiteralPath $stage -Recurse -Force

Write-Output "CodHQ IW6 $Version"
Write-Output ("Zip:    {0} ({1:N1} MB)" -f $zipPath, ($release.size / 1MB))
Write-Output ("SHA256: {0}" -f $release.sha256)
Write-Output ("Files:  {0}" -f $release.entries)
