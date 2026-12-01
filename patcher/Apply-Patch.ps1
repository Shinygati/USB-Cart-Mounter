[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$SourceDump,
    [string]$Destination = (Join-Path $PSScriptRoot 'USBCartMounter-personal.zip'),
    [string]$PatchFile = (Join-Path $PSScriptRoot 'patches/release.ucpatch'),
    [string]$SdFilesDirectory,
    [switch]$ValidateOnly
)
$ErrorActionPreference = 'Stop'
if (!( 'USBCartPatcher.Core' -as [type] )) {
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    Add-Type -TypeDefinition ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'Core.cs')))
}
$stream = [IO.File]::OpenRead((Resolve-Path -LiteralPath $PatchFile).Path)
try { $patch = [USBCartPatcher.Core]::ReadPatch($stream) } finally { $stream.Dispose() }
$source = [USBCartPatcher.Core]::ReadDump((Resolve-Path -LiteralPath $SourceDump).Path)
[USBCartPatcher.Core]::Validate($source, $patch)
$kip = [USBCartPatcher.Core]::Apply($source, $patch)
if ($ValidateOnly) {
    Write-Host ('Verified matching original FS and generated data hash: ' + [USBCartPatcher.Core]::Hex([USBCartPatcher.Core]::Hash($kip)))
    Write-Host 'Validation only: no FS KIP or personal ZIP was written.'
    return
}
if (!$SdFilesDirectory) {
    foreach ($candidate in @((Join-Path $PSScriptRoot 'SD-Files'), (Join-Path $PSScriptRoot '../SD-Files'), (Join-Path $PSScriptRoot '../release/SD-Files'))) {
        if (Test-Path -LiteralPath $candidate -PathType Container) { $SdFilesDirectory = $candidate; break }
    }
}
$fullDestination = [IO.Path]::GetFullPath($Destination)
$extension = [IO.Path]::GetExtension($fullDestination).ToLowerInvariant()
if ($extension -notin @('.zip', '.kip', '.kip1')) { throw 'Choose a .zip, .kip or .kip1 destination.' }
$zip = $extension -eq '.zip'
if ($zip -and !$SdFilesDirectory) { throw 'Keep SD-Files beside the patcher to generate a complete personal ZIP.' }
if ($zip) { $SdFilesDirectory = (Resolve-Path -LiteralPath $SdFilesDirectory).Path }
if ([string]::Equals($fullDestination, [IO.Path]::GetFullPath($SourceDump), [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Choose an output path different from your original FS dump.'
}
[USBCartPatcher.Core]::WriteOutput($fullDestination, $kip, $SdFilesDirectory, $zip)
Write-Host ('Created: ' + $fullDestination)
Write-Host 'This contains your personal FS KIP. Keep it private.'
