param(
    [string]$PatchFile = (Join-Path $PSScriptRoot 'patches\release.ucpatch'),
    [string]$PatchManifest = (Join-Path $PSScriptRoot 'patches\release.json'),
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\release'),
    [string]$SdFilesDirectory = (Join-Path $PSScriptRoot '..\release\SD-Files'),
    [switch]$ValidateOnly
)
$ErrorActionPreference = 'Stop'
# Framework compiler produces a portable Windows exe without Python or SDK requirements.
$compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if (!(Test-Path -LiteralPath $compiler)) { throw 'Windows .NET Framework 4.x compiler is required.' }
$resource = (Resolve-Path -LiteralPath $PatchFile).Path
$manifest = Get-Content -LiteralPath $PatchManifest -Raw | ConvertFrom-Json
if ((Get-FileHash -LiteralPath $resource -Algorithm SHA256).Hash.ToLowerInvariant() -ne $manifest.patch_sha256) {
    throw 'The release delta does not match its manifest. No FS dumps are used during compilation.'
}
$resource236 = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot 'patches\23.6.0.ucpatch')).Path
$manifest236 = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'patches\23.6.0.json') -Raw | ConvertFrom-Json
if ((Get-FileHash -LiteralPath $resource236 -Algorithm SHA256).Hash.ToLowerInvariant() -ne $manifest236.patch_sha256) { throw 'The 23.6.0 delta does not match its manifest.' }
$sdFolder = (Resolve-Path -LiteralPath $SdFilesDirectory).Path
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $out | Out-Null
$scratch = Join-Path $PSScriptRoot ('.build-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null
try {
    $checker = Join-Path $scratch 'CheckAssets.exe'
    & $compiler /nologo /optimize+ /target:exe "/out:$checker" /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll (Join-Path $PSScriptRoot 'Core.cs') (Join-Path $PSScriptRoot 'CheckAssets.cs')
    if ($LASTEXITCODE -ne 0) { throw 'Asset checker compilation failed.' }
    & $checker $resource $sdFolder
    if ($LASTEXITCODE -ne 0) { throw 'Release assets are invalid.' }
    & $checker $resource236 $sdFolder
    if ($LASTEXITCODE -ne 0) { throw '23.6.0 release assets are invalid.' }
    if ($ValidateOnly) { return }
    $exe = Join-Path $scratch 'USBCartMounter-Patcher.exe'
    & $compiler /nologo /optimize+ /target:winexe "/out:$exe" "/resource:$resource,release.patch" "/resource:$resource236,23.6.0.patch" /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll (Join-Path $PSScriptRoot 'Core.cs') (Join-Path $PSScriptRoot 'Program.cs')
    if ($LASTEXITCODE -ne 0) { throw 'UI compilation failed.' }
    Copy-Item -LiteralPath $exe -Destination $out -Force
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.txt') -Destination $out -Force
    $outputSd = Join-Path $out 'SD-Files'
    if (![string]::Equals([IO.Path]::GetFullPath($outputSd), [IO.Path]::GetFullPath($sdFolder), [StringComparison]::OrdinalIgnoreCase)) {
        if (Test-Path -LiteralPath $outputSd) { throw 'Use an empty output directory to avoid mixing existing SD-Files contents.' }
        Copy-Item -LiteralPath $sdFolder -Destination $outputSd -Recurse
    }
    $publicFiles = @('USBCartMounter-Patcher.exe', 'SD-Files', 'README.txt') | ForEach-Object { Join-Path $out $_ }
    $package = Join-Path $out 'USBCartMounter-Patcher.zip'
    Compress-Archive -LiteralPath $publicFiles -DestinationPath $package -Force
    Write-Host "Public release (no FS KIP): $package"
} finally {
    # Only remove the unique temporary directory created by this invocation.
    $resolvedScratch = [IO.Path]::GetFullPath($scratch)
    $tempRoot = [IO.Path]::GetFullPath($PSScriptRoot).TrimEnd('\') + '\.build-'
    if (!$resolvedScratch.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Unexpected temporary directory.' }
    Remove-Item -LiteralPath $resolvedScratch -Recurse -Force
}
